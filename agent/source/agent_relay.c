// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_relay.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

_Static_assert(SYNC_ID_LEN == BL_RELAY_ID_LEN, "the console id the relay says is the one the sync engine uses");
_Static_assert(AGENT_VERSION_MAX == BL_RELAY_VERSION_MAX, "the whole version a session carries");
_Static_assert(BL_APP_VERSION_MAX == AGENT_VERSION_MAX, "the registry's version is as long");
_Static_assert(AGENT_RC_TOO_LARGE == BL_RELAY_RC_TOO_LARGE && AGENT_RC_NO_SESSION == BL_RELAY_RC_NO_SESSION &&
               AGENT_RC_FULL == BL_RELAY_RC_FULL && AGENT_RC_DENIED == BL_RELAY_RC_DENIED,
               "the codes a homebrew reads are the ones answered");

void agent_relay_init(AgentRelay *r)
{
    memset(r, 0, sizeof(*r));
}

void agent_relay_set_link(AgentRelay *r, const char *console_id, bool online)
{
    snprintf(r->console_id, sizeof(r->console_id), "%s", console_id ? console_id : "");
    r->online = online;
}

static AgentRelaySession *session_at(AgentRelay *r, int slot, uint32_t owner)
{
    if (slot < 0 || slot >= AGENT_RELAY_SESSIONS) return NULL;
    AgentRelaySession *s = &r->sessions[slot];
    return s->open && s->owner == owner ? s : NULL;
}

static AgentRelaySession *find_module(AgentRelay *r, const char *module)
{
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++)
        if (r->sessions[i].open && !strcmp(r->sessions[i].module, module)) return &r->sessions[i];
    return NULL;
}

bool agent_relay_is_open(const AgentRelay *r, const char *module)
{
    return module && find_module((AgentRelay *)r, module) != NULL;
}

bool agent_relay_module_at(const AgentRelay *r, int i, char *module, size_t cap, char *version, size_t version_cap)
{
    if (i < 0 || i >= AGENT_RELAY_SESSIONS || !r->sessions[i].open) return false;
    const int n = snprintf(module, cap, "%s", r->sessions[i].module);
    if (n <= 0 || (size_t)n >= cap) return false;
    if (version) snprintf(version, version_cap, "%s", r->sessions[i].version);
    return true;
}

// What a homebrew asking to relay says of itself.
typedef struct {
    const char *module, *version, *name;   // name: "" none
} Asking;

static int64_t now_of(const AgentRelay *r)
{
    return r->host && r->host->time ? r->host->time(r->host->ctx) : 0;
}

static AgentRegistry registry_of(const AgentRelay *r, const char *module)
{
    return r->host && r->host->registry ? r->host->registry(r->host->ctx, module) : AgentRegistry_Absent;
}

static void note_request(AgentRelay *r, const Asking *who, const char *identity, uint64_t program_id)
{
    BlRequest q;
    memset(&q, 0, sizeof(q));
    snprintf(q.module, sizeof(q.module), "%s", who->module);
    snprintf(q.name, sizeof(q.name), "%s", who->name[0] ? who->name : who->module);
    snprintf(q.version, sizeof(q.version), "%s", who->version);
    snprintf(q.identity, sizeof(q.identity), "%s", identity);
    if (program_id) bl_identity_program(program_id, q.program_id);
    const int64_t now = now_of(r);
    if (bl_requests_note(&r->access.requests, &q, now)) r->access.requests_dirty = true;
}

static void note_activity(AgentRelay *r, const char *module, bool refused, int64_t gap)
{
    if (bl_activities_note(&r->access.activity, module, refused, now_of(r), gap)) r->access.activity_dirty = true;
}

// Queued for the journal, which the caller's lock does not let it write here.
// Past the room, the newest is not said.
static AgentRelayEvent *add_event(AgentRelay *r, AgentRelayEventKind kind, const char *module)
{
    if (r->n_events == AGENT_RELAY_EVENTS) return NULL;
    AgentRelayEvent *e = &r->events[r->n_events++];
    memset(e, 0, sizeof(*e));
    e->kind = (uint8_t)kind;
    if (bl_app_module_valid(module)) snprintf(e->module, sizeof(e->module), "%s", module);
    return e;
}

static void session_over(AgentRelay *r, const AgentRelaySession *s, AgentRelayEventKind kind, BlRelayReason why)
{
    AgentRelayEvent *e = add_event(r, kind, s->module);
    if (!e) return;
    e->reason = (uint16_t)why;
    e->published = s->published;
    e->orders = s->taken;
}

static void refused(AgentRelay *r, const char *module, BlRelayReason why)
{
    AgentRelayEvent *e = add_event(r, AgentRelayEvent_Refused, module);
    if (e) e->reason = (uint16_t)why;
    // On record only for an app the parent knows: any name can be asked.
    if (bl_app_module_valid(module) && (bl_grants_find(&r->access.grants, module) || agent_access_ours(module)))
        note_activity(r, module, true, AGENT_ACTIVITY_GAP_S);
}

// Takes a free place for the homebrew: Ok and `*slot`, or why not.
static BlRelayReason take_session(AgentRelay *r, int *slot, const AgentCall *c, const Asking *who)
{
    const BlRelayReason why = bl_relay_module_reason(who->module);
    if (why != BlRelayReason_Ok) return why;
    // PlayGuard's own level is the agent's (its app talks pg:agent).
    if (!strcmp(who->module, "playguard")) return BlRelayReason_NameReserved;

    const char *identity = c->identity && c->identity[0] ? c->identity : BL_IDENTITY_UNKNOWN;
    bool may_publish, may_orders, by_grant;
    const BlRelayReason access = agent_access_decide(&r->access, who->module, registry_of(r, who->module), identity,
                                                     &may_publish, &may_orders, &by_grant);
    if (access == BlRelayReason_Pending || access == BlRelayReason_OtherProgram)
        note_request(r, who, identity, c->program_id);
    if (access != BlRelayReason_Ok) return access;

    if (*slot >= 0 || find_module(r, who->module)) return BlRelayReason_AlreadyOpen;
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++) {
        if (r->sessions[i].open) continue;
        AgentRelaySession *s = &r->sessions[i];
        memset(s, 0, sizeof(*s));
        s->open = true;
        s->owner = c->session;
        s->may_publish = may_publish;
        s->may_orders = may_orders;
        s->by_grant = by_grant;
        snprintf(s->identity, sizeof(s->identity), "%s", identity);
        snprintf(s->module, sizeof(s->module), "%s", who->module);
        snprintf(s->version, sizeof(s->version), "%s", who->version);
        snprintf(s->name, sizeof(s->name), "%s", who->name);
        bl_relay_queue_init(&s->orders);
        *slot = i;
        return BlRelayReason_Ok;
    }
    return BlRelayReason_NoRoom;
}

bool agent_relay_asks(uint32_t cmd, const AgentCall *c, char module[BL_APP_MODULE_MAX])
{
    const void *from = NULL;
    if (cmd == BlRelayCmd_Hello && c->in && c->in_len >= sizeof(BlRelayHello))
        from = (const char *)c->in + offsetof(BlRelayHello, module);
    else if (cmd == BlRelayCmd_Open && c->buf && c->buf_len >= offsetof(BlRelayOpen, module) + BL_APP_MODULE_MAX)
        from = (const char *)c->buf + offsetof(BlRelayOpen, module);
    if (!from) return false;
    memcpy(module, from, BL_APP_MODULE_MAX);
    module[BL_APP_MODULE_MAX - 1] = '\0';
    return bl_app_module_valid(module);
}

static void opened(AgentRelay *r, const AgentRelaySession *s)
{
    AgentRelayEvent *e = add_event(r, AgentRelayEvent_Opened, s->module);
    if (e) {
        e->protocol = s->protocol;
        snprintf(e->version, sizeof(e->version), "%s", s->version);
        snprintf(e->identity, sizeof(e->identity), "%s", s->identity);
    }
    note_activity(r, s->module, false, AGENT_ACTIVITY_GAP_S);
}

static uint32_t hello(AgentRelay *r, int *slot, AgentCall *c)
{
    if (!c->out || c->out_cap < sizeof(BlRelayHelloReply)) return AGENT_RC_BAD_INPUT;
    // The protocol is read from a Hello of any size (the layout may change).
    uint32_t protocol = 0;
    if (c->in && c->in_len >= sizeof(protocol)) memcpy(&protocol, c->in, sizeof(protocol));
    BlRelayHelloReply reply;
    memset(&reply, 0, sizeof(reply));
    reply.protocol = BL_RELAY_PROTOCOL;
    memcpy(reply.console_id, r->console_id, sizeof(reply.console_id));
    reply.online = r->online ? 1 : 0;

    BlRelayHello in;
    if (protocol >= BL_RELAY_PROTOCOL_MIN && protocol <= BL_RELAY_PROTOCOL && c->in_len >= sizeof(in)) {
        memcpy(&in, c->in, sizeof(in));
        in.module[sizeof(in.module) - 1] = '\0';
        in.version[sizeof(in.version) - 1] = '\0';
        const Asking who = {in.module, in.version, ""};
        const BlRelayReason why = take_session(r, slot, c, &who);
        if (why == BlRelayReason_Ok) {
            r->sessions[*slot].protocol = (uint16_t)protocol;
            r->sessions[*slot].features = BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED;
            reply.accepted = 1;
            opened(r, &r->sessions[*slot]);
        } else {
            refused(r, who.module, why);
        }
    }
    memcpy(c->out, &reply, sizeof(reply));
    c->out_len = sizeof(reply);
    return 0;
}

static uint32_t open_session(AgentRelay *r, int *slot, AgentCall *c)
{
    if (!c->buf || !c->buf_out || c->buf_out_cap < BL_RELAY_OPEN_REPLY_MIN) return AGENT_RC_BAD_INPUT;
    // What both sides know of the request: the rest stays 0.
    BlRelayOpen in;
    memset(&in, 0, sizeof(in));
    uint32_t size = 0;
    if (c->buf_len >= sizeof(size)) memcpy(&size, c->buf, sizeof(size));
    size_t n = size < c->buf_len ? size : c->buf_len;
    if (n > sizeof(in)) n = sizeof(in);
    if (n < offsetof(BlRelayOpen, module) + sizeof(in.module)) return AGENT_RC_BAD_INPUT;
    memcpy(&in, c->buf, n);
    in.module[sizeof(in.module) - 1] = '\0';
    in.version[sizeof(in.version) - 1] = '\0';
    in.name[sizeof(in.name) - 1] = '\0';

    BlRelayOpenReply reply;
    memset(&reply, 0, sizeof(reply));
    reply.size = sizeof(reply);
    reply.features = BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED | (r->backups ? BL_RELAY_FEATURE_OUTBOX : 0);
    reply.payload_max = BL_RELAY_PAYLOAD_MAX;
    reply.order_max = BL_RELAY_ORDER_MAX;
    reply.sub_max = BL_RELAY_SUB_MAX;
    reply.order_queue = BL_RELAY_QUEUE;
    reply.publish_queue = BL_RELAY_OUTBOX;
    reply.publish_per_s = BL_RELAY_PUBLISH_PER_S;
    memcpy(reply.console_id, r->console_id, sizeof(reply.console_id));
    reply.online = r->online ? 1 : 0;

    BlRelayReason why = BlRelayReason_Ok;
    const uint16_t protocol =
        bl_relay_negotiate(in.min_protocol, in.max_protocol, BL_RELAY_PROTOCOL_MIN, BL_RELAY_PROTOCOL, &why);
    const Asking who = {in.module, in.version, in.name};
    if (protocol) why = take_session(r, slot, c, &who);
    if (why == BlRelayReason_Ok) {
        AgentRelaySession *s = &r->sessions[*slot];
        s->protocol = protocol;
        s->features = in.features;
        reply.protocol = protocol;
        if (!s->may_orders) reply.features &= ~BL_RELAY_FEATURE_ORDERS;
        if (!s->may_publish) reply.features &= ~(BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_RETAINED);
        opened(r, s);
    } else {
        refused(r, who.module, why);
    }
    reply.reason = (uint16_t)why;
    const size_t out = c->buf_out_cap < sizeof(reply) ? c->buf_out_cap : sizeof(reply);
    memcpy(c->buf_out, &reply, out);
    c->buf_out_len = out;
    return 0;
}

static uint32_t publish(AgentRelay *r, AgentRelaySession *s, const AgentCall *c)
{
    if (!s->may_publish) return AGENT_RC_DENIED;
    const char *b = (const char *)c->buf;
    if (!b || c->buf_len < 3) return AGENT_RC_BAD_INPUT;
    const bool retained = (b[0] & 1) != 0;
    const char *sub = b + 1;
    const size_t max_sub = c->buf_len - 1;
    const size_t sub_len = strnlen(sub, max_sub);
    if (sub_len == max_sub || sub_len >= BL_RELAY_SUB_MAX) return AGENT_RC_BAD_INPUT;   // no NUL, or too long
    const char *payload = sub + sub_len + 1;
    size_t n = c->buf_len - 1 - sub_len - 1;
    char topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
    if (!bl_relay_topic(s->module, sub, topic, sizeof(topic))) return AGENT_RC_BAD_INPUT;
    if (n > BL_RELAY_PAYLOAD_MAX) return AGENT_RC_TOO_LARGE;

    // The same topic again replaces the one still waiting; else a free place.
    AgentRelayOut *slot = NULL;
    for (int i = 0; i < AGENT_RELAY_OUTBOX && !slot; i++)
        if (s->out[i].used && !strcmp(s->out[i].sub, sub)) slot = &s->out[i];
    for (int i = 0; i < AGENT_RELAY_OUTBOX && !slot; i++)
        if (!s->out[i].used) slot = &s->out[i];
    if (!slot) return AGENT_RC_FULL;
    // Kept track of, to be cleared if the parent takes the app back. One of
    // ours past the room is carried all the same.
    if (retained && n && !agent_access_remember(&r->access, s->module, sub) && !agent_access_ours(s->module))
        return AGENT_RC_FULL;
    slot->used = true;
    slot->retained = retained;
    slot->sub_len = (uint16_t)sub_len;
    snprintf(slot->sub, sizeof(slot->sub), "%s", sub);
    memcpy(slot->payload, payload, n);
    slot->len = n;
    s->published++;
    return 0;
}

static uint32_t pop_order(AgentRelaySession *s, AgentCall *c)
{
    // The order goes in the mapped output buffer, its length in the reply
    // (0: none waiting): the client cannot read it from the buffer.
    if (!c->buf_out || c->buf_out_cap < 1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX || !c->out ||
        c->out_cap < sizeof(uint32_t))
        return AGENT_RC_BAD_INPUT;
    uint32_t n = 0;
    BlRelayOrder o;
    if (s->may_orders && bl_relay_queue_pop(&s->orders, &o)) {
        uint8_t *b = (uint8_t *)c->buf_out;
        const size_t sub_len = strlen(o.sub);
        b[0] = o.retained ? 1 : 0;
        memcpy(b + 1, o.sub, sub_len + 1);
        memcpy(b + 1 + sub_len + 1, o.payload, o.len);
        n = (uint32_t)(1 + sub_len + 1 + o.len);
        s->taken++;
    }
    memcpy(c->out, &n, sizeof(n));
    c->out_len = sizeof(n);
    return 0;
}

static uint32_t status(AgentRelay *r, AgentRelaySession *s, AgentCall *c)
{
    if (!c->out || c->out_cap < sizeof(BlRelayStatus)) return AGENT_RC_BAD_INPUT;
    BlRelayStatus st;
    memset(&st, 0, sizeof(st));
    st.refused = s->orders.refused;
    st.online = r->online ? 1 : 0;
    st.orders = s->orders.count;
    for (int i = 0; i < AGENT_RELAY_OUTBOX; i++) st.outbox += s->out[i].used ? 1 : 0;
    memcpy(c->out, &st, sizeof(st));
    c->out_len = sizeof(st);
    return 0;
}

void agent_relay_set_version(AgentRelay *r, const char *version)
{
    snprintf(r->version, sizeof(r->version), "%s", version ? version : "");
}

bool agent_relay_leaving(AgentRelay *r, uint64_t now_ms)
{
    if (r->leaving && !r->leaving_at) r->leaving_at = now_ms ? now_ms : 1;
    if (r->leaving && now_ms >= r->leaving_at + BL_RELAY_LEAVE_MS) r->leaving = false;
    return r->leaving;
}

// Info: what an app that manages the agent asks before and after replacing it.
static uint32_t info(const AgentRelay *r, AgentCall *c)
{
    if (c->out_cap < sizeof(BlRelayInfo)) return AGENT_RC_BAD_INPUT;
    BlRelayInfo i;
    memset(&i, 0, sizeof(i));
    i.protocol = BL_RELAY_PROTOCOL;
    snprintf(i.version, sizeof(i.version), "%.*s", BL_RELAY_WIRE_VERSION_MAX - 1, r->version);   // the whole one: InfoVersion
    i.online = r->online ? 1 : 0;
    i.leaving = r->leaving ? 1 : 0;
    for (int n = 0; n < AGENT_RELAY_SESSIONS; n++) i.modules += r->sessions[n].open ? 1 : 0;
    memcpy(c->out, &i, sizeof(i));
    c->out_len = sizeof(i);
    return 0;
}

// The whole version of the homebrew, which Hello's field cut (text, with or without its NUL).
static uint32_t set_version(AgentRelaySession *s, const AgentCall *c)
{
    const char *b = (const char *)c->buf;
    size_t n = b ? c->buf_len : 0;
    while (n && b[n - 1] == '\0') n--;
    if (!n) return AGENT_RC_BAD_INPUT;
    if (n >= sizeof(s->version)) return AGENT_RC_TOO_LARGE;
    memcpy(s->version, b, n);
    s->version[n] = '\0';
    return 0;
}

// InfoVersion: the agent's whole version, which Info's field cut.
static uint32_t info_version(const AgentRelay *r, AgentCall *c)
{
    const size_t n = strlen(r->version) + 1;
    if (!c->buf_out || c->buf_out_cap < n) return AGENT_RC_BAD_INPUT;
    memcpy(c->buf_out, r->version, n);
    c->buf_out_len = n;
    return 0;
}

bool agent_relay_held(const AgentRelay *r, const char *homebrew)
{
    for (int i = 0; i < AGENT_RELAY_HOLDS; i++)
        if (r->holds[i].session && !strcmp(r->holds[i].homebrew, homebrew)) return true;
    return false;
}

void agent_relay_unhold(AgentRelay *r, uint32_t session)
{
    for (int i = 0; i < AGENT_RELAY_HOLDS; i++)
        if (session && r->holds[i].session == session) memset(&r->holds[i], 0, sizeof(r->holds[i]));
}

bool agent_relay_send_begin(AgentRelay *r, const char *homebrew)
{
    if (r->sending[0] || strlen(homebrew) >= sizeof(r->sending) || agent_relay_held(r, homebrew)) return false;
    snprintf(r->sending, sizeof(r->sending), "%s", homebrew);
    return true;
}

void agent_relay_send_end(AgentRelay *r) { r->sending[0] = '\0'; }

// The homebrew's id of a hold or a release, "" when the buffer has none.
static void homebrew_of(const AgentCall *c, char out[AGENT_HOMEBREW_MAX])
{
    const char *b = (const char *)c->buf;
    size_t n = b ? strnlen(b, c->buf_len) : 0;
    if (n >= AGENT_HOMEBREW_MAX) n = 0;
    if (n) memcpy(out, b, n);
    out[n] = '\0';
}

static uint32_t hold(AgentRelay *r, AgentCall *c)
{
    char id[AGENT_HOMEBREW_MAX];
    homebrew_of(c, id);
    if (!id[0] || !c->session || !c->out || c->out_cap < sizeof(uint32_t)) return AGENT_RC_BAD_INPUT;
    AgentRelayHold *h = NULL;
    for (int i = 0; i < AGENT_RELAY_HOLDS; i++) {
        if (r->holds[i].session == c->session && !strcmp(r->holds[i].homebrew, id)) h = &r->holds[i];
    }
    for (int i = 0; i < AGENT_RELAY_HOLDS && !h; i++)
        if (!r->holds[i].session) h = &r->holds[i];
    if (!h) return AGENT_RC_FULL;
    h->session = c->session;
    snprintf(h->homebrew, sizeof(h->homebrew), "%s", id);
    const uint32_t busy = !strcmp(r->sending, id);
    memcpy(c->out, &busy, sizeof(busy));
    c->out_len = sizeof(busy);
    return 0;
}

static uint32_t release(AgentRelay *r, const AgentCall *c)
{
    char id[AGENT_HOMEBREW_MAX];
    homebrew_of(c, id);
    for (int i = 0; i < AGENT_RELAY_HOLDS; i++)
        if (r->holds[i].session == c->session && !strcmp(r->holds[i].homebrew, id)) memset(&r->holds[i], 0, sizeof(r->holds[i]));
    return 0;
}

uint32_t agent_relay_dispatch(AgentRelay *r, int *slot, uint32_t cmd, AgentCall *c)
{
    if (cmd == BlRelayCmd_Hello) return hello(r, slot, c);
    if (cmd == BlRelayCmd_Open) return open_session(r, slot, c);
    switch (cmd) {   // the control commands: no session needed
    case BlRelayCmd_Info:     return info(r, c);
    case BlRelayCmd_InfoVersion: return info_version(r, c);
    case BlRelayCmd_Shutdown: {
        // Not for another author's app, when it says who it is (its session
        // said a module). One that opens a session of its own for it, as the
        // managers do, cannot be told from them.
        const AgentRelaySession *own = session_at(r, *slot, c->session);
        if (own && !agent_access_ours(own->module)) return AGENT_RC_DENIED;
        r->leaving = true;
        r->leaving_at = 0;
        return 0;
    }
    case BlRelayCmd_Resume:   r->leaving = false; return 0;
    case BlRelayCmd_OutboxHold:    return r->backups ? hold(r, c) : AGENT_RC_UNKNOWN_CMD;
    case BlRelayCmd_OutboxRelease: return r->backups ? release(r, c) : AGENT_RC_UNKNOWN_CMD;
    default: break;
    }
    AgentRelaySession *s = session_at(r, *slot, c->session);
    if (!s) return AGENT_RC_NO_SESSION;
    if (cmd != BlRelayCmd_Close) note_activity(r, s->module, false, AGENT_ACTIVITY_GAP_S);
    switch (cmd) {
    case BlRelayCmd_Publish:  return publish(r, s, c);
    case BlRelayCmd_PopOrder: return pop_order(s, c);
    case BlRelayCmd_Status:   return status(r, s, c);
    case BlRelayCmd_SetVersion: return set_version(s, c);
    case BlRelayCmd_Close:    agent_relay_closed(r, *slot, c->session); *slot = -1; return 0;
    default:                  return AGENT_RC_UNKNOWN_CMD;
    }
}

void agent_relay_closed(AgentRelay *r, int slot, uint32_t owner)
{
    const AgentRelaySession *s = session_at(r, slot, owner);
    if (!s) return;
    note_activity(r, s->module, false, AGENT_ACTIVITY_CLOSE_GAP_S);
    session_over(r, s, AgentRelayEvent_Closed, BlRelayReason_Ok);
    memset(&r->sessions[slot], 0, sizeof(r->sessions[slot]));
}

void agent_relay_apply(AgentRelay *r)
{
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++) {
        AgentRelaySession *s = &r->sessions[i];
        if (!s->open) continue;
        bool may_publish, may_orders, by_grant;
        const BlRelayReason why = agent_access_decide(&r->access, s->module, registry_of(r, s->module), s->identity,
                                                      &may_publish, &may_orders, &by_grant);
        if (why == BlRelayReason_Ok) {
            s->may_publish = may_publish;
            s->may_orders = may_orders;
            s->by_grant = by_grant;
            if (!may_publish) memset(s->out, 0, sizeof(s->out));
            if (!may_orders) bl_relay_queue_init(&s->orders);
        } else if (why != BlRelayReason_Pending || s->by_grant) {
            // Pending alone ends only what a decision had admitted: one of ours
            // whose registry did not read this time stays.
            session_over(r, s, AgentRelayEvent_Ended, why);
            memset(s, 0, sizeof(*s));
        }
    }
    if (bl_requests_prune(&r->access.requests, &r->access.grants)) r->access.requests_dirty = true;
}

#define RATE_ONE  1000u                                  // one publication, in thousandths
#define RATE_FULL (BL_RELAY_PUBLISH_PER_S * RATE_ONE)    // a second's worth, sent at once at most

// The rate of `module`, refilled to now. Unknown: a full one, in a free place
// or the one counted longest ago.
static AgentRelayRate *rate_of(AgentRelay *r, const char *module, uint64_t now_ms)
{
    AgentRelayRate *oldest = &r->rates[0];
    for (int i = 0; i < AGENT_RELAY_RATES; i++) {
        AgentRelayRate *x = &r->rates[i];
        if (x->module[0] && !strcmp(x->module, module)) {
            const uint64_t since = now_ms > x->at ? now_ms - x->at : 0;
            const uint64_t left = since >= 1000 ? RATE_FULL : x->left + since * BL_RELAY_PUBLISH_PER_S;
            x->left = left > RATE_FULL ? RATE_FULL : (uint32_t)left;
            x->at = now_ms;
            return x;
        }
        if (oldest->module[0] && (!x->module[0] || x->at < oldest->at)) oldest = x;
    }
    snprintf(oldest->module, sizeof(oldest->module), "%s", module);
    oldest->left = RATE_FULL;
    oldest->at = now_ms;
    return oldest;
}

bool agent_relay_take_publish(AgentRelay *r, uint64_t now_ms, char *topic, size_t topic_cap, void *payload,
                              size_t payload_cap, size_t *payload_len, bool *retained)
{
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++) {
        AgentRelaySession *s = &r->sessions[i];
        if (!s->open) continue;
        for (int j = 0; j < AGENT_RELAY_OUTBOX; j++) {
            AgentRelayOut *o = &s->out[j];
            if (!o->used) continue;
            AgentRelayRate *rate = rate_of(r, s->module, now_ms);
            if (rate->left < RATE_ONE) break;   // its share is sent: the next module
            if (o->len > payload_cap || !bl_relay_topic(s->module, o->sub, topic, topic_cap)) return false;
            memcpy(payload, o->payload, o->len);
            *payload_len = o->len;
            *retained = o->retained;
            o->used = false;
            rate->left -= RATE_ONE;
            return true;
        }
    }
    return false;
}

bool agent_relay_put_back(AgentRelay *r, const char *topic, const void *payload, size_t len, bool retained)
{
    char module[BL_APP_MODULE_MAX];
    const char *sub = NULL;
    if (!bl_relay_split(topic, module, sizeof(module), &sub)) return false;
    AgentRelaySession *s = find_module(r, module);
    if (!s || len > sizeof(s->out[0].payload) || strlen(sub) >= sizeof(s->out[0].sub)) return false;
    AgentRelayOut *slot = NULL;
    for (int i = 0; i < AGENT_RELAY_OUTBOX; i++) {
        if (!s->out[i].used) slot = slot ? slot : &s->out[i];
        else if (!strcmp(s->out[i].sub, sub)) return false;   // a newer one waits
    }
    if (!slot) return false;
    slot->used = true;
    slot->retained = retained;
    slot->sub_len = (uint16_t)strlen(sub);
    memcpy(slot->sub, sub, strlen(sub) + 1);
    memcpy(slot->payload, payload, len);
    slot->len = len;
    return true;
}

bool agent_relay_deliver(AgentRelay *r, const char *rel_topic, const void *payload, size_t len, bool retained)
{
    char module[BL_APP_MODULE_MAX];
    const char *sub = NULL;
    if (!bl_relay_split(rel_topic, module, sizeof(module), &sub)) return false;
    AgentRelaySession *s = find_module(r, module);
    return s && s->may_orders && bl_relay_queue_push(&s->orders, sub, payload, len, retained);
}

// ---- the journal's lines ----

static const char *reason_word(uint16_t why)
{
    switch ((BlRelayReason)why) {
    case BlRelayReason_AppTooOld:       return "app-too-old";
    case BlRelayReason_AgentTooOld:     return "agent-too-old";
    case BlRelayReason_NameInvalid:     return "name-invalid";
    case BlRelayReason_NameReserved:    return "name-reserved";
    case BlRelayReason_Pending:         return "pending";
    case BlRelayReason_Revoked:         return "revoked";
    case BlRelayReason_OtherProgram:    return "other-program";
    case BlRelayReason_AlreadyOpen:     return "already-open";
    case BlRelayReason_NoRoom:          return "no-room";
    case BlRelayReason_Off:             return "off";
    default:                           return "refused";
    }
}

// A version as a homebrew says it, with nothing that could fake a line.
static void clean_version(const char *in, char *out, size_t cap)
{
    size_t n = 0;
    for (; in[n] && n + 1 < cap; n++) {
        const char ch = in[n];
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        ch == '.' || ch == '-' || ch == '+' || ch == '_';
        out[n] = ok ? ch : '?';
    }
    out[n] = '\0';
}

// Whether this was said less than a minute ago; else it is kept as said.
static bool said_lately(AgentRelay *r, const AgentRelayEvent *e, uint64_t now_ms)
{
    AgentRelaySaid *at = &r->said[0];
    for (int i = 0; i < AGENT_RELAY_SAID; i++) {
        AgentRelaySaid *x = &r->said[i];
        if (x->at && x->kind == e->kind && x->reason == e->reason && !strcmp(x->module, e->module) &&
            now_ms < x->at + AGENT_RELAY_REPEAT_MS)
            return true;
        if (x->at < at->at) at = x;
    }
    at->kind = e->kind;
    at->reason = e->reason;
    snprintf(at->module, sizeof(at->module), "%s", e->module);
    at->at = now_ms ? now_ms : 1;
    return false;
}

bool agent_relay_take_line(AgentRelay *r, uint64_t now_ms, char line[AGENT_RELAY_LINE_MAX])
{
    while (r->n_events) {
        const AgentRelayEvent e = r->events[0];
        memmove(&r->events[0], &r->events[1], --r->n_events * sizeof(r->events[0]));
        if (now_ms >= r->minute_at + 60000) {
            r->minute_at = now_ms;
            r->minute_lines = 0;
        }
        if (r->minute_lines >= AGENT_RELAY_LINES_PER_MIN || said_lately(r, &e, now_ms)) continue;
        r->minute_lines++;
        char name[BL_APP_MODULE_MAX + 8], version[AGENT_VERSION_MAX];
        if (e.module[0]) snprintf(name, sizeof(name), "app=%s", e.module);
        else snprintf(name, sizeof(name), "an app");
        clean_version(e.version, version, sizeof(version));
        switch ((AgentRelayEventKind)e.kind) {
        case AgentRelayEvent_Opened:
            snprintf(line, AGENT_RELAY_LINE_MAX, "%s opened: version %s, identity %s, protocol %u", name,
                     version[0] ? version : "?", e.identity, (unsigned)e.protocol);
            break;
        case AgentRelayEvent_Refused:
            snprintf(line, AGENT_RELAY_LINE_MAX, "%s refused: %s", name, reason_word(e.reason));
            break;
        case AgentRelayEvent_Closed:
            snprintf(line, AGENT_RELAY_LINE_MAX, "%s closed: %u published, %u order(s)", name, (unsigned)e.published,
                     (unsigned)e.orders);
            break;
        default:
            snprintf(line, AGENT_RELAY_LINE_MAX, "%s ended: %s, %u published, %u order(s)", name, reason_word(e.reason),
                     (unsigned)e.published, (unsigned)e.orders);
            break;
        }
        return true;
    }
    return false;
}
