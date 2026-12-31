// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_relay.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "bl_jread.h"
#include "sync_apply.h"

_Static_assert(AGENT_RELAY_SECRET_MAX >= BL_LINK_PASS_MAX, "the whole password is looked for");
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

uint32_t agent_relay_session_at(const AgentRelay *r, int i)
{
    return i >= 0 && i < AGENT_RELAY_SESSIONS && r->sessions[i].open ? r->sessions[i].owner : 0;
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

// ---- the journal's lines, written ----

static uint32_t hash_of(const char *a, const char *b, const char *c)
{
    uint32_t h = 2166136261u;
    const char *parts[3] = {a, b, c};
    for (int i = 0; i < 3; i++) {
        for (const char *p = parts[i]; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
        h = (h ^ 0xFFu) * 16777619u;
    }
    return h ? h : 1;
}

static uint32_t hash_bytes(const void *bytes, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)bytes)[i]) * 16777619u;
    return h;
}

// Queued for the journal, which the caller's lock does not let it write here.
// NULL past the room: counted, and told.
static AgentRelayEvent *new_line(AgentRelay *r, bool traffic, uint32_t key)
{
    if (r->n_events == AGENT_RELAY_EVENTS) {
        r->left_out++;
        return NULL;
    }
    AgentRelayEvent *e = &r->events[r->n_events++];
    memset(e, 0, sizeof(*e));
    e->traffic = traffic;
    e->key = key;
    return e;
}

__attribute__((format(printf, 4, 5)))
static void say(AgentRelay *r, bool traffic, uint32_t key, const char *fmt, ...)
{
    AgentRelayEvent *e = new_line(r, traffic, key);
    if (!e) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->text, sizeof(e->text), fmt, ap);
    va_end(ap);
}

// The words a homebrew gives for a version or a box, with nothing that could
// fake a line.
static void clean_word(const char *in, char *out, size_t cap)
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

// Whether `n` bytes of `s` name something that must not be written.
static bool names_secret(const char *s, size_t n)
{
    static const char *const WORDS[] = {"pass", "pwd", "secret", "token", "key", "pin", "auth", "cred", "cookie"};
    for (size_t i = 0; i < n; i++) {
        for (size_t w = 0; w < sizeof(WORDS) / sizeof(WORDS[0]); w++) {
            size_t k = 0;
            while (WORDS[w][k] && i + k < n && (s[i + k] | 0x20) == WORDS[w][k]) k++;
            if (!WORDS[w][k]) return true;
        }
    }
    return false;
}

// A JSON document: whether a member's name says a secret (an escaped name too:
// it cannot be read here). Cut or broken text is looked through all the same.
static bool has_secret_member(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (s[i] != '"') continue;
        const size_t from = ++i;
        bool escaped = false;
        for (; i < n && s[i] != '"'; i++)
            if (s[i] == '\\') { escaped = true; i++; }
        const size_t to = i < n ? i : n;
        size_t after = to + 1;
        while (after < n && (s[after] == ' ' || s[after] == '\t' || s[after] == '\r' || s[after] == '\n')) after++;
        if (after < n && s[after] == ':' && (escaped || names_secret(s + from, to - from))) return true;
    }
    return false;
}

static bool is_text(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        const uint8_t c = s[i];
        if (c < 0x80) {
            if ((c < 0x20 && c != '\t' && c != '\r' && c != '\n') || c == 0x7F) return false;
            i++;
            continue;
        }
        const size_t more = c >= 0xC2 && c <= 0xDF ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c <= 0xF4 ? 3 : 0;
        if (!more || i + more >= n) return false;
        for (size_t k = 1; k <= more; k++)
            if ((s[i + k] & 0xC0) != 0x80) return false;
        i += more + 1;
    }
    return true;
}

static bool holds(const char *s, size_t n, const char *word)
{
    const size_t w = strlen(word);
    for (size_t i = 0; w && i + w <= n; i++)
        if (!memcmp(s + i, word, w)) return true;
    return false;
}

// ---- what a content may show ----
// Nothing an app or its sender wrote as text: the agent does not know their
// fields, so it cannot tell a secret from a word. What is written is the shape
// (a JSON document's member names), numbers, true, false, null and the orders'
// own words.

#define SHOWN_NAME_MAX   24
#define SHOWN_NUMBER_MAX 13   // a time in milliseconds; a longer one may be anything

static bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static bool alnum_ascii(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Appends to a buffer of AGENT_RELAY_LINE_MAX; false once it is full.
static bool put(char *out, size_t *len, const char *s, size_t n)
{
    const size_t room = AGENT_RELAY_LINE_MAX - 1 - *len;
    const size_t take = n < room ? n : room;
    memcpy(out + *len, s, take);
    *len += take;
    out[*len] = '\0';
    return take == n;
}

static bool is_number(const char *s, size_t n)
{
    if (!n || n > SHOWN_NUMBER_MAX) return false;
    size_t digits = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] >= '0' && s[i] <= '9') digits++;
        else if (s[i] != '.' && !(i == 0 && s[i] == '-')) return false;
    }
    return digits > 0;
}

static bool is_word(const char *s, size_t n, const char *const *words)
{
    for (; *words; words++)
        if (strlen(*words) == n && !memcmp(s, *words, n)) return true;
    return false;
}

// A content that is not JSON: a number, a time of day or an order's word.
static bool plain_shown(const char *s, size_t n)
{
    static const char *const WORDS[] = {"true", "false", "null", "ON", "OFF", "on", "off", "PRESS", "press", "LOCK", "UNLOCK", NULL};
    if (is_number(s, n) || is_word(s, n, WORDS)) return true;
    if (n != 5 && n != 8) return false;
    for (size_t i = 0; i < n; i++)
        if (i == 2 || i == 5 ? s[i] != ':' : (s[i] < '0' || s[i] > '9')) return false;
    return true;
}

// A JSON document without its texts: a member's name is kept when it is short
// and plain ("?" else), a string's value is "…", and in a list so is a number
// (bytes may spell a key). False: something here is not JSON, show nothing.
// Cut or broken text never shows more than a whole one.
static bool json_shown(const char *s, size_t n, char out[AGENT_RELAY_LINE_MAX])
{
    static const char *const LITERALS[] = {"true", "false", "null", NULL};
    uint64_t lists = 0;   // a bit a level: 1 a list, 0 an object
    unsigned depth = 0;
    size_t len = 0;
    out[0] = '\0';
    for (size_t i = 0; i < n;) {
        const char c = s[i];
        const bool in_list = depth && ((lists >> (depth - 1)) & 1u);
        bool room = true;
        if (blank(c)) {
            room = put(out, &len, " ", 1);
            i++;
        } else if (c == '{' || c == '[') {
            if (depth == 64) return false;
            lists = c == '[' ? lists | (1ULL << depth) : lists & ~(1ULL << depth);
            depth++;
            room = put(out, &len, &c, 1);
            i++;
        } else if (c == '}' || c == ']') {
            if (depth) depth--;
            room = put(out, &len, &c, 1);
            i++;
        } else if (c == ',' || c == ':') {
            room = put(out, &len, &c, 1);
            i++;
        } else if (c == '"') {
            const size_t from = ++i;
            bool plain = true;
            for (; i < n && s[i] != '"'; i++) {
                if (s[i] == '\\') i++;
                if (i < n && !alnum_ascii(s[i]) && s[i] != '_' && s[i] != '-' && s[i] != '.') plain = false;
            }
            const size_t to = i < n ? i : n;
            i = to + 1;
            size_t after = i;
            while (after < n && blank(s[after])) after++;
            const bool name = !in_list && after < n && s[after] == ':';
            room = put(out, &len, "\"", 1);
            if (name && plain && to - from <= SHOWN_NAME_MAX) room = room && put(out, &len, s + from, to - from);
            else room = room && put(out, &len, name ? "?" : "\xE2\x80\xA6", name ? 1 : 3);
            room = room && put(out, &len, "\"", 1);
        } else {
            size_t to = i;
            while (to < n && (alnum_ascii(s[to]) || s[to] == '-' || s[to] == '+' || s[to] == '.')) to++;
            const size_t w = to - i;
            if (is_word(s + i, w, LITERALS)) room = put(out, &len, s + i, w);
            else if (is_number(s + i, w)) room = in_list ? put(out, &len, "\xE2\x80\xA6", 3) : put(out, &len, s + i, w);
            else return false;
            i = to;
        }
        if (!room) break;   // the line is full: the rest is not looked at, nor shown
    }
    return true;
}

// Appends the content of a document or an order to `line` as it may be shown,
// or why it is not written, on one line and cut on a whole character.
static void add_content(const AgentRelay *r, char line[AGENT_RELAY_LINE_MAX], const char *sub, const void *payload, size_t len)
{
    size_t at = strlen(line);
    const size_t room = AGENT_RELAY_LINE_MAX - 1 - at;
    const char *s = (const char *)payload;
    size_t first = 0;
    while (first < len && blank(s[first])) first++;
    const bool json = first < len && (s[first] == '{' || s[first] == '[');
    char shown[AGENT_RELAY_LINE_MAX];
    const char *why = NULL;
    if (!len) why = "(empty)";
    else if (r->secret[0] && holds(s, len, r->secret)) why = "(hidden: holds the broker password)";
    else if (names_secret(sub, strlen(sub)) || (json && has_secret_member(s, len))) why = "(hidden: names a secret)";
    else if (!is_text((const uint8_t *)payload, len)) why = "(not text)";
    else if (json ? !json_shown(s, len, shown) : !plain_shown(s, len)) why = "(text not shown)";
    if (why) {
        snprintf(line + at, room + 1, "%s", why);
        return;
    }
    const char *out = json ? shown : s;
    size_t n = json ? strlen(shown) : len;
    // A full buffer counts as cut: it is longer than any room.
    const bool cut = n > room;
    if (cut) {
        n = room > 3 ? room - 3 : 0;
        while (n && (out[n] & 0xC0) == 0x80) n--;
    }
    memcpy(line + at, out, n);
    at += n;
    line[at] = '\0';
    if (cut && room >= 3) memcpy(line + at, "...", 4);
}

static const char *reason_word(BlRelayReason why);

static void refused(AgentRelay *r, const char *module, BlRelayReason why)
{
    const bool named = bl_app_module_valid(module);
    say(r, false, hash_of("refused", named ? module : "", ""), "%s%s refused: %s", named ? "app=" : "an app",
        named ? module : "", reason_word(why));
    // On record only for an app the parent knows: any name can be asked.
    if (named && (bl_grants_find(&r->access.grants, module) || agent_access_ours(module)))
        note_activity(r, module, true, AGENT_ACTIVITY_GAP_S);
}

static unsigned unsent(const AgentRelaySession *s)
{
    unsigned n = 0;
    for (int i = 0; i < AGENT_RELAY_OUTBOX; i++) n += s->out[i].used ? 1u : 0u;
    return n;
}

// The session's last line: what it did, and what it leaves undone.
static void session_over(AgentRelay *r, const AgentRelaySession *s, bool ended, BlRelayReason why)
{
    char left[64] = "";
    if (unsent(s) || s->orders.count)
        snprintf(left, sizeof(left), ", %u not sent, %u order(s) not taken", unsent(s), (unsigned)s->orders.count);
    say(r, false, 0, "app=%s %s%s%s %u published, %u order(s)%s", s->module, ended ? "ended: " : "closed:",
        ended ? reason_word(why) : "", ended ? "," : "", (unsigned)s->published, (unsigned)s->taken, left);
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
    char version[AGENT_VERSION_MAX];
    clean_word(s->version, version, sizeof(version));
    say(r, false, hash_of("opened", s->module, ""), "app=%s opened: version %s, identity %s, protocol %u", s->module,
        version[0] ? version : "?", s->identity, (unsigned)s->protocol);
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

static uint32_t publish_refused(AgentRelay *r, const AgentRelaySession *s, const char *sub, const char *why, uint32_t rc)
{
    say(r, true, hash_of("publish-refused", s->module, sub), "app=%s publish%s%s refused: %s", s->module, sub[0] ? " " : "", sub,
        why);
    return rc;
}

static uint32_t publish(AgentRelay *r, AgentRelaySession *s, const AgentCall *c)
{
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
    // A topic that is not one is not repeated in the journal.
    if (!bl_relay_topic(s->module, sub, topic, sizeof(topic)))
        return publish_refused(r, s, "", "bad-topic", AGENT_RC_BAD_INPUT);
    if (!s->may_publish) return publish_refused(r, s, sub, "no-right", AGENT_RC_DENIED);
    if (n > BL_RELAY_PAYLOAD_MAX) return publish_refused(r, s, sub, "too-large", AGENT_RC_TOO_LARGE);

    // The same topic again replaces the one still waiting; else a free place.
    AgentRelayOut *slot = NULL;
    for (int i = 0; i < AGENT_RELAY_OUTBOX && !slot; i++)
        if (s->out[i].used && !strcmp(s->out[i].sub, sub)) slot = &s->out[i];
    for (int i = 0; i < AGENT_RELAY_OUTBOX && !slot; i++)
        if (!s->out[i].used) slot = &s->out[i];
    if (!slot) return publish_refused(r, s, sub, "queue-full", AGENT_RC_FULL);
    const bool replaces = slot->used;
    // Kept track of, to be cleared if the parent takes the app back. One of
    // ours past the room is carried all the same.
    if (retained && n && !agent_access_remember(&r->access, s->module, sub) && !agent_access_ours(s->module))
        return publish_refused(r, s, sub, "too-many-retained", AGENT_RC_FULL);
    slot->used = true;
    slot->retained = retained;
    slot->sub_len = (uint16_t)sub_len;
    snprintf(slot->sub, sizeof(slot->sub), "%s", sub);
    memcpy(slot->payload, payload, n);
    slot->len = n;
    s->published++;
    AgentRelayEvent *e = new_line(r, true, hash_of("publish", s->module, sub));
    if (e) {
        // Copies of what is in `r`: the line is in it too.
        char module[BL_APP_MODULE_MAX], below[BL_RELAY_SUB_MAX];
        memcpy(module, s->module, sizeof(module));
        memcpy(below, slot->sub, sizeof(below));
        snprintf(e->text, sizeof(e->text), "app=%s publish %s%s, %u B%s%s: ", module, below, retained ? ", retained" : "",
                 (unsigned)n, replaces ? ", replaces one not sent" : "", r->online ? "" : ", waits: offline");
        e->content = hash_bytes(payload, n);
        add_content(r, e->text, sub, payload, n);
    }
    return 0;
}

// What an order was, without keeping what it said.
static uint32_t order_hash(const void *payload, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) h = (h ^ ((const uint8_t *)payload)[i]) * 16777619u;
    return h;
}

static uint32_t pop_order(AgentRelay *r, AgentRelaySession *s, AgentCall *c)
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
        b[0] = (uint8_t)((o.retained ? 1 : 0) | (o.confirm ? 2 : 0));
        memcpy(b + 1, o.sub, sub_len + 1);
        memcpy(b + 1 + sub_len + 1, o.payload, o.len);
        n = (uint32_t)(1 + sub_len + 1 + o.len);
        s->taken++;
        // Handed once: the broker's copy goes, and a replay of it is known.
        agent_access_done(&r->access, s->module, o.sub, order_hash(o.payload, o.len));
        say(r, true, 0, "app=%s order %s taken by the app", s->module, o.sub);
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
        if (own && !agent_access_ours(own->module)) {
            say(r, false, hash_of("shutdown", own->module, ""), "app=%s shutdown refused: not one of Boréale's", own->module);
            return AGENT_RC_DENIED;
        }
        r->leaving = true;
        r->leaving_at = 0;
        return 0;
    }
    case BlRelayCmd_Resume:   r->leaving = false; return 0;
    case BlRelayCmd_OutboxHold:
    case BlRelayCmd_OutboxRelease: {
        if (!r->backups) return AGENT_RC_UNKNOWN_CMD;
        const bool take = cmd == BlRelayCmd_OutboxHold;
        const uint32_t rc = take ? hold(r, c) : release(r, c);
        const AgentRelaySession *own = session_at(r, *slot, c->session);
        if (own) {
            char id[AGENT_HOMEBREW_MAX], box[48];
            homebrew_of(c, id);
            clean_word(id, box, sizeof(box));
            say(r, false, hash_of(take ? "hold" : "release", own->module, box), "app=%s backup %s %s%s", own->module,
                take ? "held:" : "released:", box, rc ? ", refused" : "");
        }
        return rc;
    }
    default: break;
    }
    AgentRelaySession *s = session_at(r, *slot, c->session);
    if (!s) return AGENT_RC_NO_SESSION;
    if (cmd != BlRelayCmd_Close) note_activity(r, s->module, false, AGENT_ACTIVITY_GAP_S);
    switch (cmd) {
    case BlRelayCmd_Publish:  return publish(r, s, c);
    case BlRelayCmd_PopOrder: return pop_order(r, s, c);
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
    session_over(r, s, false, BlRelayReason_Ok);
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
            if (may_publish != s->may_publish || may_orders != s->may_orders)
                say(r, false, 0, "app=%s rights changed: publish %s, orders %s, %u not sent and %u order(s) dropped", s->module,
                    may_publish ? "yes" : "no", may_orders ? "yes" : "no", may_publish ? 0u : unsent(s),
                    may_orders ? 0u : (unsigned)s->orders.count);
            s->may_publish = may_publish;
            s->may_orders = may_orders;
            s->by_grant = by_grant;
            if (!may_publish) memset(s->out, 0, sizeof(s->out));
            if (!may_orders) bl_relay_queue_init(&s->orders);
        } else if (why != BlRelayReason_Pending || s->by_grant) {
            // Pending alone ends only what a decision had admitted: one of ours
            // whose registry did not read this time stays.
            session_over(r, s, true, why);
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

// ---- orders kept for an app that was closed ----

// The `ts` at the root of an order's JSON object (epoch seconds), 0: none.
static int64_t order_ts(const char *payload, size_t len)
{
    BlJTok t[64];
    const int n = bl_jread_parse(payload, len, t, 64);
    if (n < 1 || t[0].type != BlJ_Obj) return 0;
    int i = 1;
    for (int k = 0; k < t[0].size && i + 1 < n; k++) {
        int64_t ts = 0;
        if (bl_jread_eq(payload, &t[i], "ts")) return bl_jread_int(payload, &t[i + 1], &ts) && ts > 0 ? ts : 0;
        i = bl_jread_skip(t, n, i + 1);
    }
    return 0;
}

// Why a retained order is not handed to its app, NULL: it is. `*spent`: it
// never will be, so the broker's copy is emptied.
static const char *stale_order(const AgentRelay *r, const char *module, const char *sub, const void *payload, size_t len,
                               bool *spent)
{
    *spent = true;
    if (agent_access_was_done(&r->access, module, sub, order_hash(payload, len))) return "dropped: already taken";
    const int64_t ts = order_ts((const char *)payload, len);
    if (!ts) return "dropped: retained without a ts";
    const uint32_t ttl = r->order_ttl_min ? r->order_ttl_min : SYNC_ORDER_TTL_MAX;
    const int64_t now = now_of(r);
    const SyncReason doubt = sync_order_clock_doubt((uint64_t)now, ts, ttl);
    if (doubt != SyncReason_None) {
        *spent = doubt != SyncReason_ClockUnknown;   // unknown: judged again later
        return *spent ? "dropped: stamped ahead of the console's clock" : "dropped: the console's clock is unknown";
    }
    return sync_order_expired((uint64_t)now, ts, ttl) ? "dropped: too old" : NULL;
}

static bool queued(const AgentRelaySession *s, const char *sub, const void *payload, size_t len)
{
    for (int i = 0; i < s->orders.count; i++) {
        const BlRelayOrder *o = &s->orders.items[(s->orders.head + i) % BL_RELAY_QUEUE];
        if (!strcmp(o->sub, sub) && (!payload || (o->len == len && !memcmp(o->payload, payload, len)))) return true;
    }
    return false;
}

bool agent_relay_to_empty(const AgentRelay *r, size_t *at, char *module, size_t module_cap, char *sub, size_t sub_cap)
{
    for (; agent_access_to_empty(&r->access, at, module, module_cap, sub, sub_cap); (*at)++) {
        // A newer one waits for the app on that topic: it is the retained one now.
        const AgentRelaySession *s = find_module((AgentRelay *)r, module);
        if (!s || !queued(s, sub, NULL, 0)) return true;
    }
    return false;
}

bool agent_relay_deliver(AgentRelay *r, const char *rel_topic, const void *payload, size_t len, bool retained)
{
    char module[BL_APP_MODULE_MAX];
    const char *sub = NULL;
    if (!bl_relay_split(rel_topic, module, sizeof(module), &sub)) return false;
    // An emptied topic, the agent's own clearing included: not an order.
    if (!len) return false;
    // Kept track of, to be emptied if the parent takes the app back.
    if (bl_relay_sub_ok(sub) && (bl_grants_find(&r->access.grants, module) || agent_access_ours(module)))
        agent_access_remember(&r->access, module, sub);
    AgentRelaySession *s = find_module(r, module);
    const bool right = s && s->may_orders;
    const bool asks = right && (!r->guarded || (s->features & BL_RELAY_FEATURE_CONFIRMS));
    // The same one handed again by a new subscription, not taken yet.
    if (asks && retained && queued(s, sub, payload, len)) return true;
    bool spent = false;
    const char *stale = asks && retained ? stale_order(r, module, sub, payload, len, &spent) : NULL;
    if (stale && spent) agent_access_done(&r->access, module, sub, order_hash(payload, len));
    const bool kept = asks && !stale && bl_relay_queue_push(&s->orders, sub, payload, len, retained);
    if (kept) s->orders.items[(s->orders.head + s->orders.count - 1) % BL_RELAY_QUEUE].confirm = r->guarded;
    const bool topic = bl_relay_sub_ok(sub);
    AgentRelayEvent *e = bl_app_module_valid(module) ? new_line(r, true, 0) : NULL;
    if (e) {
        const char *what = kept ? "received, waiting for the app" : stale ? stale :
                           !s ? (retained ? "not handed: app not open" : "dropped: app not open") : !right ? "dropped: no right to orders" :
                           !asks ? "dropped: the app cannot ask on the console, and the broker is public without TLS" :
                           s->orders.count >= BL_RELAY_QUEUE ? "dropped: queue full" : "dropped: too large or bad topic";
        snprintf(e->text, sizeof(e->text), "app=%s order%s%s %s, %u B: ", module, topic ? " " : "", topic ? sub : "", what,
                 (unsigned)len);
        e->content = hash_bytes(payload, len);
        add_content(r, e->text, topic ? sub : "", payload, len);
    }
    return kept;
}

// ---- the journal's lines, read ----

static const char *reason_word(BlRelayReason why)
{
    switch (why) {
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

void agent_relay_set_secret(AgentRelay *r, const char *password)
{
    snprintf(r->secret, sizeof(r->secret), "%s", password ? password : "");
}

// Whether the same line was said under this key less than a minute ago, then
// counted; else it is kept as the last one said, and `*repeats` tells how many
// were not.
static bool said_lately(AgentRelay *r, const AgentRelayEvent *e, uint64_t now_ms, uint32_t *repeats)
{
    *repeats = 0;
    if (!e->key) return false;
    const uint32_t text = hash_of(e->text, "", "") ^ e->content;
    AgentRelaySaid *at = &r->said[0];
    bool found = false;
    for (int i = 0; i < AGENT_RELAY_SAID && !found; i++) {
        AgentRelaySaid *x = &r->said[i];
        found = x->at && x->key == e->key;
        if (found || x->at < at->at) at = x;
    }
    if (found && at->text == text && now_ms < at->at + AGENT_RELAY_REPEAT_MS) {
        at->repeats++;
        return true;
    }
    if (found) *repeats = at->repeats;
    at->key = e->key;
    at->text = text;
    at->repeats = 0;
    at->at = now_ms ? now_ms : 1;
    return false;
}

bool agent_relay_take_line(AgentRelay *r, uint64_t now_ms, char line[AGENT_RELAY_LINE_MAX])
{
    if (now_ms >= r->minute_at + 60000) {
        r->minute_at = now_ms;
        r->minute_lines = r->minute_traffic = 0;
        if (r->left_out) {
            snprintf(line, AGENT_RELAY_LINE_MAX, "%u line(s) about apps left out: too many at once", (unsigned)r->left_out);
            r->left_out = 0;
            return true;
        }
    }
    while (r->n_events) {
        const AgentRelayEvent e = r->events[0];
        memmove(&r->events[0], &r->events[1], --r->n_events * sizeof(r->events[0]));
        uint32_t repeats = 0;
        if (said_lately(r, &e, now_ms, &repeats)) continue;
        uint32_t *count = e.traffic ? &r->minute_traffic : &r->minute_lines;
        if (*count >= (e.traffic ? AGENT_RELAY_TRAFFIC_PER_MIN : AGENT_RELAY_LINES_PER_MIN)) {
            r->left_out++;
            continue;
        }
        (*count)++;
        if (repeats) {
            char times[32];
            const int n = snprintf(times, sizeof(times), " (after %u repeat(s))", (unsigned)repeats);
            const size_t len = strlen(e.text);
            const size_t keep = len + (size_t)n < AGENT_RELAY_LINE_MAX ? len : AGENT_RELAY_LINE_MAX - 1 - (size_t)n;
            snprintf(line, AGENT_RELAY_LINE_MAX, "%.*s%s", (int)keep, e.text, times);
        } else {
            snprintf(line, AGENT_RELAY_LINE_MAX, "%s", e.text);
        }
        return true;
    }
    return false;
}
