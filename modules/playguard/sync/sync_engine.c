// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_engine.h"

#include "bl_net.h"

#include <stdio.h>
#include <string.h>

#include "bl_trace.h"
#include "sync_common.h"
#include "sync_discovery.h"
#include "sync_entities.h"
#include "sync_state.h"

#define ACTIVITY_PERIOD_MS   60000ULL
#define STATE_REPUBLISH_MS   300000ULL   // an unchanged state or system document is still sent this often
#define STATE_SOON_MS        300ULL
#define DONE_FORGET_MS       30000ULL    // the retained orders have all come back this long after a connection
// Home Assistant's birth and last-will topic (its MQTT integration's default).
#define HA_STATUS_TOPIC      "homeassistant/status"
// Under <base>: the Home Assistant integration's version (retained, from it).
#define INTEGRATION_TOPIC    "integration"

static void logf_(SyncEngine *e, const char *fmt, const char *a, const char *b)
{
    if (!e->host.log) return;
    snprintf(e->line, sizeof(e->line), fmt, a ? a : "", b ? b : "");
    e->host.log(e->host.ctx, e->line);
}

static uint64_t now_posix(SyncEngine *e)
{
    return e->host.now_posix ? e->host.now_posix(e->host.ctx) : 0;
}

// The session's side of the status, copied into the engine's after each
// call that may change it.
static void mirror(SyncEngine *e)
{
    const BlStatus *b = &e->session.status;
    e->status.state = (SyncLinkState)b->state;
    e->status.protocol = b->protocol;
    memcpy(e->status.error, b->error, sizeof(e->status.error));
    e->status.online_since_ms = b->online_since_ms;
    e->status.last_publish_ms = b->last_publish_ms;
    e->status.next_attempt_ms = b->next_attempt_ms;
    e->status.connects = b->connects;
    e->status.publishes = b->publishes;
}

static bool read_only(SyncEngine *e)
{
    return e->host.read_only && e->host.read_only(e->host.ctx);
}

static void on_message(void *user, const MqttPublish *msg);
static int subscribe(SyncEngine *e);

static void identity(SyncEngine *e)
{
    char id[SYNC_ID_LEN + 1];
    sync_conf_device_id(&e->conf, id);   // this system's: a sysMMC and an emuMMC are two devices
    snprintf(e->base, sizeof(e->base), "%s/%s", e->conf.topic_prefix, id);
    // The agent is the console's one connection, shared by every homebrew: its id carries no module's name.
    if (e->source && !strcmp(e->source, "agent"))
        snprintf(e->client_id, sizeof(e->client_id), "bl-%s-link", id);
    else
        snprintf(e->client_id, sizeof(e->client_id), "pg-%s-%s", id, e->source);
}

static BlSessionConf session_conf(const SyncEngine *e)
{
    BlSessionConf c;
    memset(&c, 0, sizeof(c));
    c.host = e->conf.host;
    c.port = e->conf.port;
    c.username = e->conf.username;
    c.password = e->conf.password;
    c.version = e->conf.mqtt_version == SyncMqtt_V5     ? MQTT_V5
                : e->conf.mqtt_version == SyncMqtt_V311 ? MQTT_V311
                                                        : 0;
    c.base = e->base;
    c.client_id = e->client_id;
    return c;
}

static int session_subscribe(void *ctx)
{
    SyncEngine *e = (SyncEngine *)ctx;
    // Judged on the address this connection was made to, before anything comes on it.
    const BlIo *io = &e->session.mqtt.io;
    e->conf.guarded = !e->conf.tls && (e->broker_local ? e->broker_local(io) : bl_net_io_local(io)) == 0;
    if (e->conf.guarded)
        BL_TRACE(BL_LOG_WARN, "sync", "the broker is public and without TLS: orders are confirmed on the console");
    return subscribe(e);
}

// Orders not yet handed to the host go with the connection: still retained,
// they come back at the next one.
static void session_lost(void *ctx)
{
    SyncEngine *e = (SyncEngine *)ctx;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id && !e->queue[i].in_flight) memset(&e->queue[i], 0, sizeof(e->queue[i]));
    mirror(e);
}

static uint64_t session_now_posix(void *ctx)
{
    return now_posix((SyncEngine *)ctx);
}

static void session_log(void *ctx, const char *line)
{
    SyncEngine *e = (SyncEngine *)ctx;
    if (e->host.log) e->host.log(e->host.ctx, line);
}

void sync_engine_init(SyncEngine *e, const SyncConf *conf, BlIo io, const SyncHost *host, uint64_t (*now_ms)(void),
                      const char *source, const char *sw_version)
{
    memset(e, 0, sizeof(*e));
    e->conf = *conf;
    e->host = *host;
    e->now_ms = now_ms;
    e->source = source;
    e->sw_version = sw_version;
    e->next_id = 1;
    identity(e);
    const BlSessionConf sc = session_conf(e);
    const BlSessionHost sh = { e, session_subscribe, session_lost, session_now_posix, session_log };
    bl_session_init(&e->session, &sc, io, &sh, now_ms, on_message, e);
}

bool sync_engine_online(const SyncEngine *e)
{
    return bl_session_online(&e->session);
}

const SyncStatus *sync_engine_status(const SyncEngine *e)
{
    return &e->status;
}

size_t sync_engine_pending(const SyncEngine *e)
{
    size_t n = 0;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) n += e->queue[i].id != 0;
    return n;
}

void sync_engine_sync_now(SyncEngine *e)
{
    BL_TRACE(BL_LOG_DEBUG, "sync", "everything is published again (sync now)");
    e->want_state = e->want_activity = e->want_discovery = e->want_names = e->want_clear = true;
    e->want_capabilities = true;
    e->notices_hash = 0;
    e->state_hash = e->system_hash = e->group_hash = e->common_hash = e->people_hash = 0;
    // "online" again: another client of the same console (PlayGuard's own
    // session, handing over to the agent) may have left "offline" behind.
    e->want_online = true;
}

void sync_engine_state_changed(SyncEngine *e)
{
    e->want_state = true;
}

void sync_engine_activity_changed(SyncEngine *e)
{
    e->want_activity = true;
}

void sync_engine_discovery_changed(SyncEngine *e)
{
    e->want_discovery = true;
}

int sync_engine_publish(SyncEngine *e, const char *sub, const char *payload, size_t len, bool retained)
{
    char rel[96];
    if (!sync_topic_sub(sub, rel, sizeof(rel))) {
        BL_TRACE(BL_LOG_DEBUG, "sync", "publish %.40s refused: not a topic of ours", sub);
        return -1;
    }
    const int rc = bl_session_publish(&e->session, rel, payload, len, retained);
    // With its module: a console's id in it (what one console tells another)
    // then follows "playguard/", which the journal's filter hides.
    BL_TRACE(rc == 0 ? BL_LOG_VERBOSE : BL_LOG_DEBUG, "sync", "published %.60s (%u B)%s", rel, (unsigned)len, rc == 0 ? "" : ": not sent");
    mirror(e);
    return rc;
}

int sync_engine_publish_relay(SyncEngine *e, const char *rel, const void *payload, size_t len, bool retained)
{
    // Only another module's level: not PlayGuard's, not the console's own.
    if (!rel || !strncmp(rel, SYNC_MODULE "/", sizeof(SYNC_MODULE)) || sync_topic_is_device(rel)) return -1;
    const int rc = bl_session_publish(&e->session, rel, payload, len, retained);
    BL_TRACE(rc == 0 ? BL_LOG_VERBOSE : BL_LOG_DEBUG, "sync", "relayed %.60s (%u B)%s", rel, (unsigned)len, rc == 0 ? "" : ": not sent");
    mirror(e);
    return rc;
}

int sync_engine_publish_stream(SyncEngine *e, const char *sub, size_t len, bool retained, SyncReadFn read, void *ctx)
{
    char rel[96];
    if (!sync_topic_sub(sub, rel, sizeof(rel))) return -1;
    const int rc = bl_session_publish_stream(&e->session, rel, len, retained, read, ctx, e->scratch, sizeof(e->scratch));
    mirror(e);
    return rc;
}

void sync_engine_stop(SyncEngine *e)
{
    BL_TRACE(BL_LOG_DEBUG, "sync", "engine stopped");
    bl_session_stop(&e->session);
    e->discovery_published = false;
    session_lost(e);
}

void sync_engine_restart(SyncEngine *e, const SyncConf *conf, BlIo io)
{
    bl_session_set_io(&e->session, io);
    sync_engine_reconfigure(e, conf);
}

bool sync_engine_guarded(const SyncEngine *e)
{
    return e->conf.guarded;
}

// One-shot orders expire after this: a delay turned off does not hold on a
// broker anyone on the way can write to.
static uint32_t order_ttl(const SyncEngine *e)
{
    return e->conf.guarded && !e->conf.order_ttl_min ? SYNC_ORDER_TTL_MIN : e->conf.order_ttl_min;
}

// A stamped order done that must still be recognised: while guarded, anyone on
// the way can send it again, until it would be too old anyway.
static bool done_kept(SyncEngine *e, const SyncDone *d)
{
    return e->conf.guarded && d->ts && !sync_order_expired(now_posix(e), d->ts, order_ttl(e));
}

uint32_t sync_engine_order_ttl(const SyncEngine *e)
{
    return order_ttl(e);
}

void sync_engine_reconfigure(SyncEngine *e, const SyncConf *conf)
{
    const bool reconnect = strcmp(conf->host, e->conf.host) || conf->port != e->conf.port || conf->tls != e->conf.tls ||
                           strcmp(conf->ca_file, e->conf.ca_file) || strcmp(conf->username, e->conf.username) ||
                           strcmp(conf->password, e->conf.password) || strcmp(conf->console_id, e->conf.console_id) ||
                           conf->emummc != e->conf.emummc || strcmp(conf->topic_prefix, e->conf.topic_prefix) ||
                           strcmp(conf->discovery_prefix, e->conf.discovery_prefix) ||
                           conf->allow_anonymous != e->conf.allow_anonymous || conf->enabled != e->conf.enabled ||
                           conf->mqtt_version != e->conf.mqtt_version;
    const bool discovery_off = e->conf.ha_discovery && !conf->ha_discovery;
    bl_session_woke(&e->session);
    if (reconnect || discovery_off) {
        // Clear the old discovery while still connected under the old identity.
        if (bl_session_online(&e->session) && e->conf.ha_discovery && (discovery_off || !conf->enabled ||
                                                          strcmp(conf->console_id, e->conf.console_id) ||
                                                          conf->emummc != e->conf.emummc ||
                                                          strcmp(conf->discovery_prefix, e->conf.discovery_prefix))) {
            char topic[160];
            if (sync_discovery_topic(&e->conf, topic, sizeof(topic)))
                bl_session_publish_topic(&e->session, topic, "", 0, true);
            e->discovery_published = false;
        }
    }
    BL_TRACE(BL_LOG_DEBUG, "sync", "settings changed: %s%s", reconnect ? "reconnecting" : "kept the connection",
             discovery_off ? ", discovery turned off" : "");
    if (reconnect) sync_engine_stop(e);
    const bool guarded = !reconnect && e->conf.guarded;   // judged at the connection, which stays
    e->conf = *conf;
    e->conf.guarded = guarded;
    identity(e);
    const BlSessionConf sc = session_conf(e);
    bl_session_configure(&e->session, &sc, reconnect);   // another broker, or another version asked: "auto" tries 5.0 again
    bl_session_retry_now(&e->session);
    mirror(e);
    sync_engine_sync_now(e);
}

// ---- receiving ----

static uint32_t hash(const char *a, const char *b)
{
    uint32_t h = 2166136261u;
    for (const char *p = a; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    h = (h ^ '/') * 16777619u;
    for (const char *p = b; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    return h ? h : 1;
}

static bool entity_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

// The order done and not known to be cleared that `entity` had, NULL if none.
static SyncDone *find_done(SyncEngine *e, const char *entity)
{
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->done[i].entity[0] && !strcmp(e->done[i].entity, entity)) return &e->done[i];
    return NULL;
}

static void remember_done(SyncEngine *e, const SyncQueued *q)
{
    SyncDone *d = find_done(e, q->entity);
    for (size_t i = 0; i < SYNC_QUEUE_MAX && !d; i++)
        if (!e->done[i].entity[0]) d = &e->done[i];
    if (!d) d = &e->done[e->next_done++ % SYNC_QUEUE_MAX];
    memset(d, 0, sizeof(*d));
    memcpy(d->entity, q->entity, sizeof(d->entity));
    d->hash = hash(q->entity, q->payload);
    d->ts = q->ts;
    d->connection = e->session.status.connects;
    e->done_changes++;
}

static void forget_done(SyncEngine *e, SyncDone *d)
{
    memset(d, 0, sizeof(*d));
    e->done_changes++;
}

size_t sync_engine_done_write(const SyncEngine *e, const BlKvFile *f, char *out, size_t cap)
{
    if (!bl_kv_may_rewrite(f, SYNC_DONE_SCHEMA)) return 0;
    int n = snprintf(out, cap, "schema=%u\n", SYNC_DONE_SCHEMA);
    for (size_t i = 0; i < SYNC_QUEUE_MAX && n > 0 && (size_t)n < cap; i++) {
        const SyncDone *d = &e->done[i];
        if (d->entity[0]) n += snprintf(out + n, cap - (size_t)n, "done=%s %08x %lld\n", d->entity, (unsigned)d->hash, (long long)d->ts);
    }
    return n <= 0 || (size_t)n >= cap ? 0 : bl_kv_write_kept(f, out, cap, (size_t)n);
}

typedef struct {
    SyncEngine *e;
    BlKvFile   *f;
    size_t      n;
} DoneRead;

static void on_done(void *ctx, const char *key, const char *value)
{
    DoneRead *r = (DoneRead *)ctx;
    if (strcmp(key, "done")) {
        bl_kv_keep(r->f, key, value);
        return;
    }
    SyncDone d;
    unsigned h = 0;
    long long ts = 0;
    memset(&d, 0, sizeof(d));
    if (r->n >= SYNC_QUEUE_MAX || sscanf(value, "%39s %8x %lld", d.entity, &h, &ts) != 3) return;
    d.hash = h;
    d.ts = ts;
    r->e->done[r->n++] = d;
}

void sync_engine_done_parse(SyncEngine *e, BlKvFile *f, const char *text, size_t len)
{
    memset(e->done, 0, sizeof(e->done));
    DoneRead r = { e, f, 0 };
    bl_kv_read(f, text, len, on_done, &r);
    if (f->schema != SYNC_DONE_SCHEMA) memset(e->done, 0, sizeof(e->done));
}

// SYNC_ID_LEN lower-case hex digits at `p` (not '\0' ended).
static bool sync_group_console_ok_n(const char *p)
{
    char id[SYNC_ID_LEN + 1];
    memcpy(id, p, SYNC_ID_LEN);
    id[SYNC_ID_LEN] = '\0';
    return sync_group_console_ok(id);
}

// `<prefix>/<another console>/…`: a card, a state or an availability of
// another console of the broker, for the group. true: it was one (taken or
// not); this console's own topics are not.
static bool peer_message(SyncEngine *e, const MqttPublish *msg)
{
    const size_t pl = strlen(e->conf.topic_prefix);
    if (msg->topic_len < pl + 1 + SYNC_ID_LEN + 2 || memcmp(msg->topic, e->conf.topic_prefix, pl) || msg->topic[pl] != '/' ||
        msg->topic[pl + 1 + SYNC_ID_LEN] != '/')
        return false;
    char id[SYNC_ID_LEN + 1];
    memcpy(id, msg->topic + pl + 1, SYNC_ID_LEN);
    id[SYNC_ID_LEN] = '\0';
    const size_t bl = strlen(e->base);
    if (bl == pl + 1 + SYNC_ID_LEN && !memcmp(msg->topic, e->base, bl)) return false;   // this console
    if (!sync_group_console_ok(id)) return false;
    if (e->conf.guarded) {   // nobody can confirm what another console says: nothing of it is taken
        BL_TRACE(BL_LOG_VERBOSE, "group", "a topic of console ..%s not taken: the broker is public and without TLS", SYNC_GROUP_TAIL(id));
        return true;
    }
    const char *rest = msg->topic + pl + 1 + SYNC_ID_LEN + 1;
    const size_t rl = msg->topic_len - (pl + 1 + SYNC_ID_LEN + 1);
    static const struct {
        const char *rest;
        SyncPeerDoc what;
        bool        below;   // the topic goes on after `rest` (a date)
    } DOCS[] = {
        { SYNC_MODULE "/" SYNC_GROUP_TOPIC, SyncPeerDoc_Group, false },
        { SYNC_MODULE "/state", SyncPeerDoc_State, false },
        { "availability", SyncPeerDoc_Availability, false },
        { SYNC_MODULE "/activity", SyncPeerDoc_Activity, false },
        { SYNC_MODULE "/activity/", SyncPeerDoc_Day, true },
        { SYNC_MODULE "/names", SyncPeerDoc_Names, false },
        { SYNC_MODULE "/" SYNC_PEOPLE_TOPIC, SyncPeerDoc_People, false },
    };
    // What that console asks or answers this one: `playguard/<this console>/want` and `…/days`.
    const char *self = e->base + pl + 1;
    const size_t ml = strlen(SYNC_MODULE) + 1;
    if (rl > ml + SYNC_ID_LEN + 1 && !memcmp(rest, SYNC_MODULE "/", ml) && rest[ml + SYNC_ID_LEN] == '/' && sync_group_console_ok_n(rest + ml)) {
        const char *word = rest + ml + SYNC_ID_LEN + 1;
        const size_t wl = rl - (ml + SYNC_ID_LEN + 1);
        const bool want = wl == 4 && !memcmp(word, "want", 4), days = wl == 4 && !memcmp(word, "days", 4);
        if ((want || days) && !memcmp(rest + ml, self, SYNC_ID_LEN) && !e->no_module && e->host.peer) {
            BL_TRACE(BL_LOG_VERBOSE, "group", "%s of console ..%s for this one came (%u B%s)", want ? "a request" : "an answer", SYNC_GROUP_TAIL(id),
                     (unsigned)msg->payload_len, msg->retain ? ", retained" : "");
            e->host.peer(e->host.ctx, id, want ? SyncPeerDoc_Want : SyncPeerDoc_Days, (const char *)msg->payload, msg->payload_len);
        } else {
            BL_TRACE(BL_LOG_VERBOSE, "group", "what console ..%s tells another one: not read", SYNC_GROUP_TAIL(id));
        }
        return true;
    }
    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++) {
        const size_t dl = strlen(DOCS[i].rest);
        if (DOCS[i].below ? rl <= dl || memcmp(rest, DOCS[i].rest, dl) : rl != dl || memcmp(rest, DOCS[i].rest, rl)) continue;
        if (e->no_module || !e->host.peer) {
            BL_TRACE(BL_LOG_VERBOSE, "group", "%s of console ..%s ignored: %s", DOCS[i].rest, SYNC_GROUP_TAIL(id), e->no_module ? "PlayGuard's module is off" : "no group here");
            return true;
        }
        BL_TRACE(BL_LOG_VERBOSE, "group", "%.*s of console ..%s came (%u B%s)", (int)(DOCS[i].what == SyncPeerDoc_Day ? rl : dl), rest, SYNC_GROUP_TAIL(id),
                 (unsigned)msg->payload_len, msg->retain ? ", retained" : "");
        e->host.peer(e->host.ctx, id, DOCS[i].what, (const char *)msg->payload, msg->payload_len);
        return true;
    }
    BL_TRACE(BL_LOG_VERBOSE, "group", "a topic of console ..%s that is not followed: dropped", SYNC_GROUP_TAIL(id));
    return true;
}

static void on_message(void *user, const MqttPublish *msg)
{
    SyncEngine *e = (SyncEngine *)user;

    // Home Assistant (re)started: publish everything again. Its birth message
    // is on homeassistant/status whatever the discovery prefix.
    const size_t sn = sizeof(HA_STATUS_TOPIC) - 1;
    if (msg->topic_len == sn && !memcmp(msg->topic, HA_STATUS_TOPIC, sn)) {
        BL_TRACE(BL_LOG_INFO, "sync", "Home Assistant says %.*s", (int)(msg->payload_len > 16 ? 16 : msg->payload_len), (const char *)msg->payload);
        if (msg->payload_len == 6 && !memcmp(msg->payload, "online", 6)) sync_engine_sync_now(e);
        return;
    }

    if (peer_message(e, msg)) return;

    // <base>/integration: the Home Assistant integration says which version runs.
    const size_t bl = strlen(e->base);
    const size_t il = sizeof(INTEGRATION_TOPIC) - 1;
    if (msg->topic_len == bl + 1 + il && !memcmp(msg->topic, e->base, bl) && msg->topic[bl] == '/' &&
        !memcmp(msg->topic + bl + 1, INTEGRATION_TOPIC, il)) {
        if (msg->payload_len <= SYNC_INTEGRATION_MAX && e->host.integration)
            e->host.integration(e->host.ctx, (const char *)msg->payload, msg->payload_len);
        BL_TRACE(BL_LOG_DEBUG, "sync", "the integration's version came (%u B)", (unsigned)msg->payload_len);
        return;
    }

    // <base>/<module>/…/set for another homebrew, relayed through the agent.
    if (e->host.relay && msg->topic_len > bl + 1 && !memcmp(msg->topic, e->base, bl) && msg->topic[bl] == '/') {
        const char *rel = msg->topic + bl + 1;
        const size_t rl = msg->topic_len - bl - 1;
        const bool own = rl >= sizeof(SYNC_MODULE) && !memcmp(rel, SYNC_MODULE "/", sizeof(SYNC_MODULE));
        if (!own && rl > 4 && !memcmp(rel + rl - 4, "/set", 4)) {
            char topic[96];
            if (rl >= sizeof(topic)) {
                BL_TRACE(BL_LOG_WARN, "sync", "a relayed topic of %u B is too long: dropped", (unsigned)rl);
                return;
            }
            memcpy(topic, rel, rl);
            topic[rl] = '\0';
            BL_TRACE(BL_LOG_DEBUG, "sync", "order for another homebrew: %.60s (%u B)", topic, (unsigned)msg->payload_len);
            e->host.relay(e->host.ctx, topic, msg->payload, msg->payload_len, msg->retain);
            return;
        }
    }

    // <base>/playguard/<entity>/set: not taken while the module is off (the
    // broker keeps a retained order for when it is on again).
    if (e->no_module) {
        BL_TRACE(BL_LOG_VERBOSE, "sync", "message ignored: PlayGuard's module is off");
        return;
    }
    const size_t ml = sizeof(SYNC_MODULE "/") - 1;
    if (msg->topic_len < bl + 1 + ml + 5 || memcmp(msg->topic, e->base, bl) || msg->topic[bl] != '/' ||
        memcmp(msg->topic + bl + 1, SYNC_MODULE "/", ml))
        return;
    if (memcmp(msg->topic + msg->topic_len - 4, "/set", 4)) return;
    const size_t en = msg->topic_len - bl - 1 - ml - 4;
    if (en == 0 || en >= SYNC_ENTITY_MAX) return;
    char entity[SYNC_ENTITY_MAX];
    memcpy(entity, msg->topic + bl + 1 + ml, en);
    entity[en] = '\0';
    for (size_t i = 0; i < en; i++)
        if (!entity_char(entity[i])) return;

    // An empty payload clears a retained order (ours, echoed back, or the
    // sender taking it back): drop it if still queued.
    if (msg->payload_len == 0) {
        for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
            if (e->queue[i].id && !e->queue[i].in_flight && !strcmp(e->queue[i].entity, entity))
                memset(&e->queue[i], 0, sizeof(e->queue[i]));
        SyncDone *d = find_done(e, entity);
        if (d && !done_kept(e, d)) forget_done(e, d);
        BL_TRACE(BL_LOG_VERBOSE, "sync", "order %.40s cleared on the broker", entity);
        return;
    }
    if (msg->payload_len >= SYNC_PAYLOAD_MAX) {
        e->status.dropped++;
        BL_TRACE(BL_LOG_WARN, "sync", "order %.40s dropped: %u B is over the limit (%u dropped so far)", entity,
                 (unsigned)msg->payload_len, (unsigned)e->status.dropped);
        return;
    }

    // Plain text, or an envelope that says when the order was sent.
    char value[SYNC_PAYLOAD_MAX];
    SyncOrderMeta meta;
    const SyncReason unwrapped = sync_order_unwrap((const char *)msg->payload, msg->payload_len, value, sizeof(value), &meta);
    if (unwrapped != SyncReason_None) {
        // Not read, not guessed at: refused, which also clears it on the broker.
        BL_TRACE(BL_LOG_WARN, "sync", "order %.40s: its envelope is not read (%s, schema %d, newest known %d)", entity,
                 sync_reason_name(unwrapped), meta.schema, SYNC_ORDER_SCHEMA);
        meta.ts = 0;
        const size_t n = msg->payload_len < sizeof(value) - 1 ? msg->payload_len : sizeof(value) - 1;
        memcpy(value, msg->payload, n);
        value[n] = '\0';
        meta.schema = -1;   // queued only to be refused
    } else {
        BL_TRACE(BL_LOG_VERBOSE, "sync", "order %.40s: %s", entity,
                 !meta.schema ? "plain text" : meta.ts ? "envelope, stamped" : "envelope, no stamp");
    }

    // An order stays retained until it is done: a new subscription (a
    // replay, a new connection) hands it over again, RETAIN 1, while it is
    // carried out. Already taken. A press while it runs comes live, RETAIN 0.
    if (msg->retain)
        for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) {
            const SyncQueued *q = &e->queue[i];
            if (q->id && q->in_flight && !strcmp(q->entity, entity) && !strcmp(q->payload, value) && q->ts == meta.ts) {
                BL_TRACE(BL_LOG_VERBOSE, "sync", "order %.40s already under way: replay ignored", entity);
                return;
            }
        }

    // Done already, the clear lost with the connection: cleared again at the
    // next turn. Anything else for this entity took its place.
    SyncDone *done = find_done(e, entity);
    if (done && (msg->retain || done_kept(e, done)) && done->hash == hash(entity, value) && done->ts == meta.ts) {
        BL_TRACE(BL_LOG_INFO, "sync", "order %.40s came back after it was done: not carried out again", entity);
        if (msg->retain) done->back = true;
        return;
    }
    if (done) forget_done(e, done);

    // The newest order for an entity replaces one still waiting in the queue.
    SyncQueued *slot = NULL;
    for (size_t i = 0; i < SYNC_QUEUE_MAX && !slot; i++)
        if (e->queue[i].id && !e->queue[i].in_flight && !strcmp(e->queue[i].entity, entity)) slot = &e->queue[i];
    for (size_t i = 0; i < SYNC_QUEUE_MAX && !slot; i++)
        if (!e->queue[i].id) slot = &e->queue[i];
    if (!slot) {
        // Full: it stays retained on the broker and is asked again after these (ask_the_rest).
        e->status.dropped++;
        if (msg->retain) e->more_orders = true;
        BL_TRACE(BL_LOG_WARN, "sync", "order %.40s dropped: the queue is full (it comes back after them)", entity);
        return;
    }
    memset(slot, 0, sizeof(*slot));
    memcpy(slot->entity, entity, en + 1);
    memcpy(slot->payload, value, strlen(value) + 1);
    slot->ts = meta.ts;
    slot->bad_envelope = meta.schema < 0;
    slot->retained = msg->retain;
    slot->id = e->next_id++;
    if (e->next_id == 0) e->next_id = 1;
    slot->group = slot->id;
    slot->received_ms = e->now_ms();
    BL_TRACE(BL_LOG_DEBUG, "sync", "order #%u queued: %.40s%s (%u B)%s", (unsigned)slot->id, entity,
             msg->retain ? ", retained" : "", (unsigned)msg->payload_len, slot->ts ? ", stamped" : "");
}

// ---- orders ----

static const char *event_type(const SyncOutcome *out)
{
    if (out->applied) return "command_applied";
    if (out->reason == SyncReason_Waiting) return "command_waiting";
    return "command_rejected";
}

static void publish_event(SyncEngine *e, const char *type, const char *entity, const char *payload, SyncReason reason,
                          bool rc_set, uint32_t rc)
{
    char json[512];
    const size_t n = sync_event_build(e->source, now_posix(e), type, entity, payload, reason, rc_set, rc, json,
                                      sizeof(json));
    if (n) sync_engine_publish(e, "event", json, n, false);
}

void sync_engine_event(SyncEngine *e, const char *type, const char *entity)
{
    publish_event(e, type, entity, NULL, SyncReason_None, false, 0);
}

// Whether an order's text may be told back: only one this engine reads (a
// number out of range is still a number). Anything else may be a secret sent
// under an order it does not know, and an event is kept by whoever follows it.
static bool tellable(const SyncQueued *q)
{
    SyncIntent in;
    if (q->bad_envelope) return false;
    const SyncReason r = sync_apply_parse(q->entity, q->payload, strlen(q->payload), &in);
    return r == SyncReason_None || r == SyncReason_OutOfRange;
}

// ---- the child's time request (sync_ask.h) ----

static void reject(SyncEngine *e, SyncQueued *q, SyncReason reason);
static void accept(SyncEngine *e, SyncQueued *q);
static void publish_changed(SyncEngine *e, const char *sub, uint32_t *last_hash, uint64_t *last_ms, uint64_t now, size_t n);

void sync_engine_set_ask(SyncEngine *e, SyncAsk *ask)
{
    e->ask = ask;
    e->ask_on = e->conf.time_requests;
}

bool sync_engine_order_approved(const char *entity)
{
    return entity && !strcmp(entity, SYNC_ASK_ENTITY);
}

static void ask_today(SyncEngine *e, char day[11])
{
    day[0] = '\0';
    if (e->host.today) e->host.today(e->host.ctx, day);
}

static void ask_tick(SyncEngine *e)
{
    if (!e->ask) return;
    char day[11];
    ask_today(e, day);
    sync_ask_tick(e->ask, e->conf.time_requests, now_posix(e), day);
}

SyncAskBlock sync_engine_ask_blocker(SyncEngine *e, bool limited_today)
{
    if (!e->ask) return SyncAskBlock_Disabled;
    ask_tick(e);
    return sync_ask_blocker(e->ask, &e->conf, bl_session_online(&e->session) && !e->no_module, read_only(e), limited_today,
                            now_posix(e));
}

SyncAskBlock sync_engine_ask(SyncEngine *e, uint16_t minutes, bool limited_today)
{
    SyncAskBlock block = sync_engine_ask_blocker(e, limited_today);
    if (block == SyncAskBlock_None && (minutes < SYNC_ASK_MIN_MINUTES || minutes > SYNC_ASK_MAX_MINUTES))
        block = SyncAskBlock_Invalid;
    if (block != SyncAskBlock_None) {
        BL_TRACE(BL_LOG_DEBUG, "ask", "no request made: %s", sync_ask_block_name(block));
        return block;
    }
    char day[11];
    ask_today(e, day);
    sync_ask_make(e->ask, minutes, now_posix(e), day, e->now_ms());
    e->want_state = true;
    return SyncAskBlock_None;
}

void sync_engine_time_given(SyncEngine *e, uint16_t minutes)
{
    if (!e->ask) return;
    ask_tick(e);
    if (sync_ask_grant(e->ask, minutes, now_posix(e))) e->want_state = true;
}

// An order applied that gave extra time: the waiting request is granted.
static void ask_order_applied(SyncEngine *e, const SyncQueued *q)
{
    SyncIntent in;
    if (!e->ask || sync_apply_parse(q->entity, q->payload, strlen(q->payload), &in) != SyncReason_None) return;
    if ((in.kind == SyncIntent_BonusTime || in.kind == SyncIntent_GroupBonusTime) && in.minutes)
        sync_engine_time_given(e, in.minutes);
}

// The retained document, and the event of a request not told yet.
static void publish_ask(SyncEngine *e, uint64_t now)
{
    if (!e->ask) return;
    if (e->ask_on && !e->conf.time_requests) {
        sync_engine_publish(e, SYNC_ASK_TOPIC, "", 0, true);
        e->ask_hash = 0;
    }
    e->ask_on = e->conf.time_requests;
    if (!e->conf.time_requests || e->no_module) return;
    const size_t n = sync_ask_build(e->ask, e->source, e->scratch, sizeof(e->scratch));
    if (!n) return;
    publish_changed(e, SYNC_ASK_TOPIC, &e->ask_hash, &e->ask_pub_ms, now, n);
    if (e->ask->status == SyncAsk_Pending && !e->ask->told && bl_session_online(&e->session)) {
        // The event's payload is the order that grants it as asked.
        char answer[24];
        snprintf(answer, sizeof(answer), "%s:%u", e->ask->id, (unsigned)e->ask->minutes);
        publish_event(e, SYNC_ASK_EVENT, NULL, answer, SyncReason_None, false, 0);
        if (bl_session_online(&e->session)) sync_ask_told(e->ask);
        BL_TRACE(BL_LOG_DEBUG, "ask", "request told");
    }
}

// The parent's answer: checked against the waiting request. A refusal, or a
// decline, is the engine's to finish (true); a grant goes on to the host.
static bool ask_answer(SyncEngine *e, SyncQueued *q, const SyncIntent *in)
{
    SyncReason why = SyncReason_None;
    if (e->conf.policy == SyncPolicy_Off) why = SyncReason_PolicyOff;
    else if (!e->conf.time_requests || !e->ask) why = SyncReason_RequestsOff;
    else {
        ask_tick(e);
        why = sync_ask_match(e->ask, in->profile);
    }
    if (why == SyncReason_None && e->answering) why = SyncReason_Busy;   // used once
    if (why != SyncReason_None) {
        BL_TRACE(BL_LOG_INFO, "ask", "answer refused: %s", sync_reason_name(why));
        reject(e, q, why);
        return true;
    }
    if (in->minutes) return false;
    sync_ask_decline(e->ask, now_posix(e));
    accept(e, q);
    return true;
}

// Reports one queued order's outcome and frees its slot.
void sync_engine_notices(SyncEngine *e, const SyncNotice *n, size_t count)
{
    for (size_t i = 0; i < count && e->n_notices < SYNC_NOTICE_MAX; i++) e->notices[e->n_notices++] = n[i];
}

static void publish_notices(SyncEngine *e)
{
    for (size_t i = 0; i < e->n_notices; i++) {
        char json[256];
        const size_t n = sync_notice_build(e->source, now_posix(e), &e->notices[i], json, sizeof(json));
        if (n) sync_engine_publish(e, "event", json, n, false);
    }
    e->n_notices = 0;
}

static void clear_order(SyncEngine *e, const char *entity)
{
    char sub[SYNC_ENTITY_MAX + 8];
    snprintf(sub, sizeof(sub), "%s/set", entity);
    sync_engine_publish(e, sub, "", 0, true);
}

static void finish_one(SyncEngine *e, SyncQueued *q, const SyncOutcome *out)
{
    q->in_flight = true;   // telling it can lose the connection, which drops the orders not handed over (session_lost)
    const bool waiting = out->reason == SyncReason_Waiting;
    const uint32_t h = hash(q->entity, q->payload);
    bool already = false;
    if (waiting) {
        for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) already = already || e->waiting[i] == h;
        if (!already)
            for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
                if (!e->waiting[i]) {
                    e->waiting[i] = h;
                    break;
                }
    } else {
        for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
            if (e->waiting[i] == h) e->waiting[i] = 0;
    }
    if (!already) {
        const bool rc_set = out->rc != 0;
        publish_event(e, event_type(out), q->entity, tellable(q) ? q->payload : NULL, out->reason, rc_set, out->rc);
    }
    BL_TRACE(waiting ? BL_LOG_DEBUG : BL_LOG_INFO, "sync", "order %.40s: %s%s%s (%u ms in the queue)", q->entity,
             waiting ? "waiting" : out->applied ? "applied" : "refused: ", waiting || out->applied ? "" : sync_reason_name(out->reason),
             out->rc ? ", console rc set" : "", (unsigned)(e->now_ms() - q->received_ms));
    if (e->answering == q->id) e->answering = 0;
    if (out->applied) ask_order_applied(e, q);
    if (!waiting) {
        // Used once: clear it on the broker.
        remember_done(e, q);
        clear_order(e, q->entity);
        e->more_room = true;
        e->status.orders++;
        if (!out->applied) e->status.rejected++;
        snprintf(e->status.last_result, sizeof(e->status.last_result), "%s: %s", q->entity,
                 out->applied ? "applied" : sync_reason_name(out->reason));
    }
    memset(q, 0, sizeof(*q));
    e->want_state = true;
    e->next_state_ms = e->now_ms() + STATE_SOON_MS;
}

static void finish_group(SyncEngine *e, uint32_t group, const SyncOutcome *out)
{
    // All of them are done, whatever telling the first does to the connection.
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id && e->queue[i].group == group) e->queue[i].in_flight = true;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id && e->queue[i].group == group) finish_one(e, &e->queue[i], out);
}

void sync_engine_order_done(SyncEngine *e, uint32_t id, const SyncOutcome *out)
{
    finish_group(e, id, out);
}

void sync_engine_order_requeue(SyncEngine *e, uint32_t id)
{
    if (e->answering == id) e->answering = 0;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id && e->queue[i].group == id) e->queue[i].in_flight = false;
}

static void reject(SyncEngine *e, SyncQueued *q, SyncReason reason)
{
    SyncOutcome out;
    sync_outcome_init(&out);
    out.reason = reason;
    finish_one(e, q, &out);
}

static void accept(SyncEngine *e, SyncQueued *q)
{
    SyncOutcome out;
    sync_outcome_init(&out);
    out.applied = true;
    finish_one(e, q, &out);
}

static bool is_limit(SyncIntentKind k)
{
    return k == SyncIntent_LimitDay || k == SyncIntent_LimitUniform || k == SyncIntent_LimitsWeek;
}

// Oldest first among the free orders.
static SyncQueued *next_order(SyncEngine *e)
{
    SyncQueued *best = NULL;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) {
        SyncQueued *q = &e->queue[i];
        if (q->id && !q->in_flight && (!best || q->id < best->id)) best = q;
    }
    return best;
}

static void handle_engine_order(SyncEngine *e, SyncQueued *q, const SyncIntent *in)
{
    if (in->kind == SyncIntent_Discovery) {
        if (e->conf.ha_discovery != in->on) {
            if (!in->on && e->discovery_published) {
                char topic[160];
                if (sync_discovery_topic(&e->conf, topic, sizeof(topic)))
                    bl_session_publish_topic(&e->session, topic, "", 0, true);
                e->discovery_published = false;
            }
            e->conf.ha_discovery = in->on;
            if (e->host.conf_changed) e->host.conf_changed(e->host.ctx, &e->conf);
            if (in->on) e->want_discovery = true;
        }
        accept(e, q);
        return;
    }
    if (in->kind == SyncIntent_SyncNow) {
        sync_engine_sync_now(e);
        accept(e, q);
        return;
    }
    // ExportReport (a host without SyncHost.report gets it as an order)
    const size_t n = e->host.report(e->host.ctx, e->scratch, sizeof(e->scratch));
    if (!n) {
        reject(e, q, SyncReason_Busy);
        return;
    }
    if (e->conf.publish_report) sync_engine_publish(e, "report", e->scratch, n, true);
    accept(e, q);
}

// The orders done that came back are cleared again; those that did not come
// back with this connection's retained messages were cleared: forgotten, the
// same press later is a new one.
static void settle_done(SyncEngine *e)
{
    const bool all_back = e->now_ms() - e->connected_ms >= DONE_FORGET_MS;
    for (size_t i = 0; i < SYNC_QUEUE_MAX && bl_session_online(&e->session); i++) {
        SyncDone *d = &e->done[i];
        if (!d->entity[0]) continue;
        if (d->back) {
            d->back = false;
            d->connection = e->session.status.connects;
            clear_order(e, d->entity);
        } else if (all_back && d->connection != e->session.status.connects && !done_kept(e, d)) {
            forget_done(e, d);
        }
    }
}

static void process_orders(SyncEngine *e)
{
    const uint64_t now = e->now_ms();
    // Limits keep coming while a slider moves: wait for a pause.
    uint64_t newest_limit = 0;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) {
        SyncIntent tmp;
        const SyncQueued *q = &e->queue[i];
        if (q->id && !q->in_flight && sync_apply_parse(q->entity, q->payload, strlen(q->payload), &tmp) == SyncReason_None &&
            is_limit(tmp.kind) && q->received_ms > newest_limit)
            newest_limit = q->received_ms;
    }
    const bool limits_settled = newest_limit == 0 || now - newest_limit >= SYNC_LIMIT_SETTLE_MS;

    for (int guard = 0; guard < SYNC_QUEUE_MAX; guard++) {
        SyncQueued *q = next_order(e);
        if (!q || !bl_session_online(&e->session)) return;
        SyncIntent in;
        if (q->bad_envelope) {
            reject(e, q, SyncReason_Invalid);
            continue;
        }
        const SyncReason parsed = sync_apply_parse(q->entity, q->payload, strlen(q->payload), &in);
        if (parsed != SyncReason_None) {
            BL_TRACE(BL_LOG_DEBUG, "sync", "order %.40s does not parse: %s", q->entity, sync_reason_name(parsed));
            reject(e, q, parsed);
            continue;
        }
        // A one-shot order that waited on the broker for the console to come
        // back (RETAIN 1) is too old to be what was meant: not carried out.
        // A live one is fresh whatever the clocks say, and a setting (a limit,
        // a switch) stays retained without a delay.
        if (!sync_intent_is_one_shot(in.kind)) {
            BL_TRACE(BL_LOG_VERBOSE, "sync", "order %.40s is a setting: no delay", q->entity);
        } else if (!q->retained || !q->ts) {
            BL_TRACE(BL_LOG_VERBOSE, "sync", "order %.40s: %s, no delay checked", q->entity, q->retained ? "no stamp" : "live");
        } else if (sync_order_clock_doubt(now_posix(e), q->ts, order_ttl(e)) != SyncReason_None) {
            // Its age cannot be told: the console's clock is not set, or is
            // behind the sender's (an RTC reset reads as the far past, so an
            // old order would look fresh). Refused and cleared on the broker.
            const SyncReason doubt = sync_order_clock_doubt(now_posix(e), q->ts, order_ttl(e));
            BL_TRACE(BL_LOG_WARN, "sync", "order %.40s refused (%s): stamp %lld, console clock %llu (tolerance %u s): cleared on the broker",
                     q->entity, sync_reason_name(doubt), (long long)q->ts, (unsigned long long)now_posix(e), (unsigned)SYNC_ORDER_SKEW_S);
            reject(e, q, doubt);
            continue;
        } else if (sync_order_expired(now_posix(e), q->ts, order_ttl(e))) {
            const int64_t age = (int64_t)now_posix(e) - q->ts;
            BL_TRACE(BL_LOG_INFO, "sync", "order %.40s expired: sent %lld s ago, delay %u min (clocks may differ by %u s): ignored, cleared on the broker",
                     q->entity, (long long)age, (unsigned)e->conf.order_ttl_min, (unsigned)SYNC_ORDER_SKEW_S);
            reject(e, q, SyncReason_Expired);
            continue;
        } else {
            BL_TRACE(BL_LOG_DEBUG, "sync", "order %.40s is %lld s old (delay %u min): kept", q->entity,
                     (long long)((int64_t)now_posix(e) - q->ts), (unsigned)e->conf.order_ttl_min);
        }
        const bool answer = sync_engine_order_approved(q->entity);
        if (answer && ask_answer(e, q, &in)) continue;
        // A report the host cannot write here (it reads the console on
        // another thread) goes to it like an order.
        const bool host_report = in.kind == SyncIntent_ExportReport && !e->host.report;
        if (!sync_intent_on_console(in.kind) && !host_report) {
            if (e->conf.policy == SyncPolicy_Off && !sync_intent_harmless(in.kind) && in.kind != SyncIntent_Discovery) {
                reject(e, q, SyncReason_PolicyOff);
                continue;
            }
            handle_engine_order(e, q, &in);
            continue;
        }
        if (!host_report) {
            if (e->conf.policy == SyncPolicy_Off) {
                reject(e, q, SyncReason_PolicyOff);
                continue;
            }
            if (sync_intent_needs_timer_writes(in.kind) && !e->conf.remote_timer_writes) {
                reject(e, q, SyncReason_TimerWritesDisabled);
                continue;
            }
            if (read_only(e)) {
                reject(e, q, SyncReason_ReadOnly);
                continue;
            }
        }
        if (is_limit(in.kind)) {
            if (!limits_settled) {
                BL_TRACE(BL_LOG_VERBOSE, "sync", "limit orders wait for a pause (%u ms)", (unsigned)SYNC_LIMIT_SETTLE_MS);
                return;   // the next turn
            }
            // Every limit order waiting, in the order they came, as one week.
            SyncIntent week;
            memset(&week, 0, sizeof(week));
            week.kind = SyncIntent_LimitsWeek;
            for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) {
                SyncQueued *c = &e->queue[i];
                SyncIntent ci;
                if (!c->id || c->in_flight) continue;
                if (sync_apply_parse(c->entity, c->payload, strlen(c->payload), &ci) != SyncReason_None ||
                    !is_limit(ci.kind))
                    continue;
                c->group = q->id;
            }
            // Apply them oldest first, so a later one wins on the same day.
            uint32_t last = 0;
            for (;;) {
                SyncQueued *m = NULL;
                for (size_t i = 0; i < SYNC_QUEUE_MAX; i++) {
                    SyncQueued *c = &e->queue[i];
                    if (c->id && c->group == q->id && c->id > last && (!m || c->id < m->id)) m = c;
                }
                if (!m) break;
                last = m->id;
                SyncIntent ci;
                sync_apply_parse(m->entity, m->payload, strlen(m->payload), &ci);
                for (int d = 0; d < 7; d++)
                    if (ci.mask & (1u << d)) week.days[d] = ci.days[d];
                week.mask |= ci.mask;
            }
            in = week;
        }
        SyncOutcome out;
        sync_outcome_init(&out);
        if (answer) e->answering = q->id;
        const bool final = e->host.order(e->host.ctx, q->group, &in, q->entity, q->payload, q->retained, &out);
        if (final) {
            finish_group(e, q->group, &out);
        } else {
            const uint32_t g = q->group;
            for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
                if (e->queue[i].id && e->queue[i].group == g) e->queue[i].in_flight = true;
        }
    }
}

// ---- publishing ----

static void publish_discovery(SyncEngine *e)
{
    char topic[160];
    if (!sync_discovery_topic(&e->conf, topic, sizeof(topic))) return;
    const size_t n_profiles = e->host.profiles ? e->host.profiles(e->host.ctx, e->profiles, 16) : 0;
    if (e->host.device) e->host.device(e->host.ctx, &e->device);
    SyncDiscovery d = { &e->conf, e->sw_version, read_only(e), (const char(*)[SYNC_PROFILE_MAX])e->profiles, n_profiles,
                        &e->device };
    const size_t n = sync_discovery_build(&d, e->scratch, sizeof(e->scratch));
    BL_TRACE(BL_LOG_DEBUG, "sync", "discovery: %u B for %u profile(s)", (unsigned)n, (unsigned)n_profiles);
    if (!n) {
        logf_(e, "remote link: the discovery does not fit%s%s", NULL, NULL);
        return;
    }
    if (bl_session_publish_topic(&e->session, topic, e->scratch, n, true) == 0) {
        e->session.status.publishes++;
        e->discovery_published = true;
    }
}

// What is not published leaves nothing on the broker: its documents are
// cleared (an empty retained publish) at each connection and when the
// settings change. The finished days (activity/<date>) are PlayGuard's to
// clear, which knows their dates.
static void clear_unpublished(SyncEngine *e)
{
    BL_TRACE(BL_LOG_DEBUG, "sync", "clearing what is not published%s", e->no_module ? " (the module is off)" : "");
    if (e->no_module) {
        // Without PlayGuard's module nothing of its stays on the broker: its
        // documents and the console's discovery as the agent published them.
        // The finished days (activity/<date>) are PlayGuard's to clear, which
        // knows their dates.
        static const char *const OWN[] = { "state", "activity", "week", "names", "games", "report", SYNC_GROUP_TOPIC, SYNC_COMMON_TOPIC, SYNC_PEOPLE_TOPIC, SYNC_ASK_TOPIC };
        for (size_t i = 0; i < sizeof(OWN) / sizeof(OWN[0]); i++) sync_engine_publish(e, OWN[i], "", 0, true);
        char topic[160];
        if (sync_discovery_topic(&e->conf, topic, sizeof(topic))) bl_session_publish_topic(&e->session, topic, "", 0, true);
        e->discovery_published = false;
        return;
    }
    if (!e->conf.time_requests) sync_engine_publish(e, SYNC_ASK_TOPIC, "", 0, true);
    e->ask_hash = 0;
    static const struct {
        SyncPublish what;
        const char *sub;
    } DOCS[] = {
        { SyncPublish_Activity, "activity" },
        { SyncPublish_Activity, "week" },
        { SyncPublish_Activity, "names" },
        { SyncPublish_Games, "games" },
        { SyncPublish_Report, "report" },
    };
    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++)
        if (!sync_conf_publishes(&e->conf, DOCS[i].what)) sync_engine_publish(e, DOCS[i].sub, "", 0, true);
}

// "YYYY-MM-DD" of the UTC day `days` after 1970-01-01 (H. Hinnant's
// civil_from_days).
static void date_of(int64_t days, char out[32])
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned doe = (unsigned)(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;
    const int64_t y = (int64_t)yoe + era * 400 + (m <= 2);
    snprintf(out, 32, "%04d-%02u-%02u", (int)y, m, d);
}

static void clear_topic(SyncEngine *e, const char *topic)
{
    bl_session_publish_topic(&e->session, topic, "", 0, true);
}

// A schema-1 settings file published under <legacy>/<id>/ with no module
// level, and the discovery's device was playguard_<id>: what is left of
// that tree is cleared once (empty retained publishes), then the settings
// saved without it. The icons are left to PlayGuard, which knows which it
// sent (icons.txt).
static void clear_legacy(SyncEngine *e)
{
    char id[SYNC_ID_LEN + 1], old[96], topic[160];
    sync_conf_device_id(&e->conf, id);
    snprintf(old, sizeof(old), "%s/%s", e->conf.legacy_prefix, id);
    static const char *const DOCS[] = { "state", "activity", "week", "names", "games", "report" };
    for (size_t i = 0; i < sizeof(DOCS) / sizeof(DOCS[0]); i++) {
        snprintf(topic, sizeof(topic), "%s/%s", old, DOCS[i]);
        clear_topic(e, topic);
    }
    // At the same prefix, the availability and the system document are
    // where they were; under another one, they go too.
    if (strcmp(e->conf.legacy_prefix, e->conf.topic_prefix)) {
        snprintf(topic, sizeof(topic), "%s/availability", old);
        clear_topic(e, topic);
        snprintf(topic, sizeof(topic), "%s/system", old);
        clear_topic(e, topic);
    }
    // Orders still retained on the old topics would never be read again.
    size_t n = 0;
    const SyncEntity *list = sync_entities(&n);
    for (size_t i = 0; i < n; i++) {
        if (list[i].write == SyncWrite_None) continue;
        snprintf(topic, sizeof(topic), "%s/%s/set", old, list[i].id);
        clear_topic(e, topic);
    }
    // The finished days (the console keeps 14), a day either side for the
    // time zone.
    const uint64_t t = now_posix(e);
    for (int d = 0; t && d < 16; d++) {
        char date[32];
        date_of((int64_t)(t / 86400) + 1 - d, date);
        snprintf(topic, sizeof(topic), "%s/activity/%s", old, date);
        clear_topic(e, topic);
    }
    snprintf(topic, sizeof(topic), "%s/device/playguard_%s/config", e->conf.discovery_prefix, id);
    clear_topic(e, topic);
    if (!bl_session_online(&e->session)) return;   // cut short: tried again at the next connection
    logf_(e, "remote link: cleared the topics under %s/ (before %s)", old, e->conf.topic_prefix);
    e->conf.legacy_prefix[0] = '\0';
    if (e->host.conf_changed) e->host.conf_changed(e->host.ctx, &e->conf);
}

// Every homebrew's shared bell (the host's sync_notices), when it changed.
static void publish_shared_bell(SyncEngine *e)
{
    const size_t n = e->host.notices && bl_session_online(&e->session)
                         ? e->host.notices(e->host.ctx, e->scratch, sizeof(e->scratch)) : 0;
    if (!n) return;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)e->scratch[i]) * 16777619u;
    h = h ? h : 1;
    if (h != e->notices_hash && sync_engine_publish(e, "notices", e->scratch, n, true) == 0) e->notices_hash = h;
}

// FNV-1a of a document without the numbers that move with the clock alone
// (`"ts":` and `"uptime_s":`): two documents that differ only by them are the
// same document, resent at the heartbeat (STATE_REPUBLISH_MS) and not before.
static uint32_t doc_hash(const char *doc, size_t n)
{
    static const char *const SKIP[] = {"\"ts\":", "\"uptime_s\":"};
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n;) {
        size_t skip = 0;
        for (size_t k = 0; k < sizeof(SKIP) / sizeof(SKIP[0]); k++) {
            const size_t l = strlen(SKIP[k]);
            if (doc[i] == '"' && i + l <= n && !memcmp(doc + i, SKIP[k], l)) skip = l;
        }
        if (skip) {
            for (size_t k = 0; k < skip; k++) h = (h ^ (uint8_t)doc[i + k]) * 16777619u;
            i += skip;
            while (i < n && ((doc[i] >= '0' && doc[i] <= '9') || doc[i] == '-')) i++;   // the value is left out
            continue;
        }
        h = (h ^ (uint8_t)doc[i++]) * 16777619u;
    }
    return h ? h : 1;
}

// Publishes a retained document unless it is the one already out and recent.
static void publish_changed(SyncEngine *e, const char *sub, uint32_t *last_hash, uint64_t *last_ms, uint64_t now, size_t n)
{
    const uint32_t h = doc_hash(e->scratch, n);
    if (h == *last_hash && now - *last_ms < STATE_REPUBLISH_MS) {
        BL_TRACE(BL_LOG_VERBOSE, "sync", "%s unchanged (%u B): not sent again", sub, (unsigned)n);
        return;
    }
    if (sync_engine_publish(e, sub, e->scratch, n, true) == 0) {
        *last_hash = h;
        *last_ms = now;
    }
}

// This console's group card, with the state: what the other consoles read to
// list it, to see a request and to confirm a link.
static void publish_group(SyncEngine *e, uint64_t now)
{
    if (!e->host.group || e->no_module || !bl_session_online(&e->session)) return;
    const size_t n = e->host.group(e->host.ctx, e->scratch, sizeof(e->scratch));
    if (!n) {
        BL_TRACE(BL_LOG_VERBOSE, "group", "no card to publish now");
        return;
    }
    const uint32_t before = e->group_hash;
    publish_changed(e, SYNC_GROUP_TOPIC, &e->group_hash, &e->group_pub_ms, now, n);
    if (e->group_hash != before) BL_TRACE(BL_LOG_DEBUG, "group", "card published (%u B)", (unsigned)n);
}

// What this console works out of the time its group shares: what Home
// Assistant shows of the household, and how it learns a console is lost.
static void publish_common(SyncEngine *e, uint64_t now)
{
    if (!e->host.common || e->no_module || !bl_session_online(&e->session)) return;
    const size_t n = e->host.common(e->host.ctx, e->scratch, sizeof(e->scratch));
    if (!n) {
        BL_TRACE(BL_LOG_VERBOSE, "common", "no common time to publish now");
        return;
    }
    const uint32_t before = e->common_hash;
    publish_changed(e, SYNC_COMMON_TOPIC, &e->common_hash, &e->common_pub_ms, now, n);
    if (e->common_hash != before) BL_TRACE(BL_LOG_DEBUG, "common", "common time published (%u B)", (unsigned)n);
}

// Who plays on the linked consoles: each one publishes the table it holds, so
// that a console away when it was written still gets it.
static void publish_people(SyncEngine *e, uint64_t now)
{
    if (!e->host.people || e->no_module || !bl_session_online(&e->session)) return;
    const size_t n = e->host.people(e->host.ctx, e->scratch, sizeof(e->scratch));
    // No table: the topic is cleared once a connection.
    if (!n && e->people_hash == doc_hash(e->scratch, 0)) return;
    const uint32_t before = e->people_hash;
    publish_changed(e, SYNC_PEOPLE_TOPIC, &e->people_hash, &e->people_pub_ms, now, n);
    if (e->people_hash != before) BL_TRACE(BL_LOG_DEBUG, "group", n ? "who plays published (%u B)" : "who plays cleared (%u B)", (unsigned)n);
}

static void publish_due(SyncEngine *e)
{
    const uint64_t now = e->now_ms();
    if (e->want_discovery) {
        e->want_discovery = false;
        if (e->conf.ha_discovery && !e->no_module) publish_discovery(e);
    }
    if (!bl_session_online(&e->session)) return;
    if (e->want_clear) {
        e->want_clear = false;
        clear_unpublished(e);
        e->state_hash = 0;   // the broker lost the state document: the next one goes out even if unchanged
    }
    if (e->want_online && bl_session_announce(&e->session) >= 0) e->want_online = false;
    if (e->want_capabilities) {
        SyncRelayModule relayed[SYNC_RELAY_MODULES];
        size_t n_relayed = 0;
        for (size_t i = 0; i < e->n_relay_modules; i++) {
            if (!e->relay_open[i]) continue;
            snprintf(relayed[n_relayed].name, sizeof(relayed[n_relayed].name), "%s", e->relay_modules[i]);
            snprintf(relayed[n_relayed].version, sizeof(relayed[n_relayed].version), "%s", e->relay_versions[i]);
            n_relayed++;
        }
        // The console, as the host reads it for the discovery (no reader: a Switch).
        SyncDevice console;
        memset(&console, 0, sizeof(console));
        if (e->host.device) e->host.device(e->host.ctx, &console);
        const size_t n = sync_capabilities_build(e->sw_version, console.model == ConsoleModel_Switch2, !e->no_module, e->group_confirm, relayed, n_relayed, e->scratch,
                                                 sizeof(e->scratch));
        if (n && sync_engine_publish(e, "capabilities", e->scratch, n, true) == 0) e->want_capabilities = false;
    }
    if (e->conf.legacy_prefix[0]) clear_legacy(e);
    if (e->want_state || now >= e->next_state_ms) {
        if (now >= e->next_state_ms || e->want_state) {
            size_t n = e->host.state && !e->no_module ? e->host.state(e->host.ctx, e->scratch, sizeof(e->scratch)) : 0;
            if (n) publish_changed(e, "state", &e->state_hash, &e->state_pub_ms, now, n);
            if (!e->no_module) publish_notices(e);   // what building the state found (the host's sync_watch)
            n = e->host.system && bl_session_online(&e->session) ? e->host.system(e->host.ctx, e->scratch, sizeof(e->scratch)) : 0;
            if (n) publish_changed(e, "system", &e->system_hash, &e->system_pub_ms, now, n);
            publish_shared_bell(e);
            publish_group(e, now);
            publish_common(e, now);
            publish_people(e, now);
            publish_ask(e, now);
            if (n && e->host.device && e->conf.ha_discovery && !e->no_module) {
                SyncDevice dev;
                e->host.device(e->host.ctx, &dev);
                if (dev.model != e->device.model || dev.hos_version != e->device.hos_version ||
                    dev.ams_version != e->device.ams_version || strcmp(dev.nickname, e->device.nickname))
                    e->want_discovery = true;
            }
            e->want_state = false;
            e->next_state_ms = now + (uint64_t)e->conf.poll_s * 1000ULL;
        }
    }
    if (!bl_session_online(&e->session)) return;
    if (!e->no_module && e->conf.publish_activity && e->host.activity && (e->want_activity || now >= e->next_activity_ms)) {
        const size_t n = e->host.activity(e->host.ctx, e->scratch, sizeof(e->scratch));
        if (n) sync_engine_publish(e, "activity", e->scratch, n, true);
        e->want_activity = false;
        e->next_activity_ms = now + ACTIVITY_PERIOD_MS;
    }
}

static void relay_filter(const SyncEngine *e, size_t i, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s/+/set", e->base, e->relay_modules[i]);
}

// The group's filters: every console's card (`with_cards`), and what is read
// of the consoles followed from `first` on. All optional. -1 when
// the connection failed on it.
static int subscribe_group(SyncEngine *e, size_t first, bool with_cards)
{
    if (!e->host.peer || e->no_module) return 0;
    // Six filters a console followed: its state, its availability, its play
    // time (today's and the finished days: `activity/#` is both), its names,
    // what it asks or answers this console (`<this console>/+`), and who plays.
    // One SUBSCRIBE a console, so that the packet stays small.
    char filters[6][160];
    const char *topics[6];
    static const uint8_t qos[6] = { 1, 1, 1, 1, 1, 1 };
    for (size_t i = 0; i < 6; i++) topics[i] = filters[i];
    const char *self = e->base + strlen(e->conf.topic_prefix) + 1;
    size_t count = 0;
    int refused = 0;
    if (with_cards) {
        snprintf(filters[0], sizeof(filters[0]), "%s/+/" SYNC_MODULE "/" SYNC_GROUP_TOPIC, e->conf.topic_prefix);
        refused = bl_session_subscribe(&e->session, topics, qos, 1, 0);
        count = 1;
    }
    for (size_t i = first; refused >= 0 && i < e->n_followed; i++) {
        const char *id = e->followed[i];
        snprintf(filters[0], sizeof(filters[0]), "%s/%s/" SYNC_MODULE "/state", e->conf.topic_prefix, id);
        snprintf(filters[1], sizeof(filters[0]), "%s/%s/availability", e->conf.topic_prefix, id);
        snprintf(filters[2], sizeof(filters[0]), "%s/%s/" SYNC_MODULE "/activity/#", e->conf.topic_prefix, id);
        snprintf(filters[3], sizeof(filters[0]), "%s/%s/" SYNC_MODULE "/names", e->conf.topic_prefix, id);
        snprintf(filters[4], sizeof(filters[0]), "%s/%s/" SYNC_MODULE "/%.*s/+", e->conf.topic_prefix, id, SYNC_ID_LEN, self);
        snprintf(filters[5], sizeof(filters[0]), "%s/%s/" SYNC_MODULE "/" SYNC_PEOPLE_TOPIC, e->conf.topic_prefix, id);
        const int r = bl_session_subscribe(&e->session, topics, qos, 6, 0);
        refused = r < 0 ? -1 : refused + r;
        count += 6;
    }
    if (!count) return 0;
    BL_TRACE(refused != 0 ? BL_LOG_WARN : BL_LOG_DEBUG, "group", "subscribed to %u filter(s) of the group (%u console(s) followed): %s (%d refused)",
             (unsigned)count, (unsigned)(e->n_followed - first), refused < 0 ? "failed" : "ok", refused < 0 ? 0 : refused);
    if (refused > 0) logf_(e, "remote link: the broker refused %s filter(s) of the linked consoles: they are not seen", refused == (int)count ? "the" : "some", NULL);
    return refused < 0 ? -1 : 0;
}

void sync_engine_group_follow(SyncEngine *e, const char (*ids)[SYNC_ID_LEN + 1], size_t n)
{
    if (n > SYNC_GROUP_MEMBERS_MAX) n = SYNC_GROUP_MEMBERS_MAX;
    // The ones kept stay in their order, the new ones follow: only these are subscribed to now.
    char next[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
    size_t kept = 0, total = 0;
    memset(next, 0, sizeof(next));
    for (size_t i = 0; i < e->n_followed; i++)
        for (size_t k = 0; k < n; k++)
            if (!strcmp(e->followed[i], ids[k])) {
                memcpy(next[total++], e->followed[i], SYNC_ID_LEN + 1);
                break;
            }
    kept = total;
    for (size_t k = 0; k < n; k++) {
        if (!sync_group_console_ok(ids[k])) continue;
        bool have = false;
        for (size_t i = 0; i < total; i++) have = have || !strcmp(next[i], ids[k]);
        if (!have) memcpy(next[total++], ids[k], SYNC_ID_LEN + 1);
    }
    if (kept == e->n_followed && total == kept) return;   // the same consoles
    BL_TRACE(BL_LOG_INFO, "group", "following %u linked console(s) (%u before, %u new)", (unsigned)total, (unsigned)e->n_followed,
             (unsigned)(total - kept));
    memcpy(e->followed, next, sizeof(next));
    e->n_followed = total;
    if (total > kept && bl_session_online(&e->session) && subscribe_group(e, kept, false) < 0) bl_session_lost(&e->session);
}

void sync_engine_common_changed(SyncEngine *e)
{
    e->common_hash = 0;
    e->want_state = true;
}

void sync_engine_people_changed(SyncEngine *e)
{
    e->people_hash = 0;
    e->want_state = true;
}

void sync_engine_group_changed(SyncEngine *e)
{
    e->group_hash = 0;
    e->want_state = true;
}

static int subscribe(SyncEngine *e)
{
    char orders[160], integration[160];
    char relay[SYNC_RELAY_MODULES][160];
    snprintf(orders, sizeof(orders), "%s/" SYNC_MODULE "/+/set", e->base);
    snprintf(integration, sizeof(integration), "%s/" INTEGRATION_TOPIC, e->base);
    const char *topics[3 + SYNC_RELAY_MODULES] = { orders, HA_STATUS_TOPIC, integration };
    uint8_t qos[3 + SYNC_RELAY_MODULES] = { 1, 0, 1 };
    size_t count = 3;
    if (e->no_module) {   // PlayGuard's orders are not ours to take: the other two filters only
        topics[0] = HA_STATUS_TOPIC;
        topics[1] = integration;
        qos[0] = 0;
        qos[1] = 1;
        count = 2;
    }
    // One filter per module relayed, never `+/+/set`: that one would cover
    // PlayGuard's own orders a second time.
    for (size_t i = 0; i < e->n_relay_modules; i++) {
        relay_filter(e, i, relay[i], sizeof(relay[i]));
        topics[count] = relay[i];
        qos[count++] = 1;
    }
    // The integration's version, and the other homebrews' orders, are
    // optional: a broker's access list that leaves them out does not keep the
    // link down.
    const size_t base_count = e->no_module ? 2 : 3;
    const int refused = bl_session_subscribe(&e->session, topics, qos, count, e->no_module ? 1 : 2);
    BL_TRACE(refused < 0 ? BL_LOG_WARN : BL_LOG_DEBUG, "sync", "subscribed to %u filter(s): %s (%d optional refused)", (unsigned)count,
             refused < 0 ? "failed" : "ok", refused < 0 ? 0 : refused);
    if (refused > 0 && count == base_count)
        logf_(e, "remote link: the broker refused %s%s, the integration's version stays unknown", integration, NULL);
    else if (refused > 0)
        logf_(e, "remote link: the broker refused %s or an order topic of another homebrew", integration, NULL);
    if (refused < 0) return -1;
    return subscribe_group(e, 0, true);
}

// The module's place in the engine's list; -1: it has none.
static int relay_find(const SyncEngine *e, const char *module)
{
    for (size_t i = 0; i < e->n_relay_modules; i++)
        if (!strcmp(e->relay_modules[i], module)) return (int)i;
    return -1;
}

// Subscribes to the module's orders: the retained ones come (back) with it.
static void relay_subscribe(SyncEngine *e, size_t i)
{
    // Offline: the next connection subscribes to them with the rest.
    if (!bl_session_online(&e->session)) return;
    char filter[160];
    relay_filter(e, i, filter, sizeof(filter));
    const char *topics[1] = { filter };
    const uint8_t qos[1] = { 1 };
    if (bl_session_subscribe(&e->session, topics, qos, 1, 0) > 0)
        logf_(e, "remote link: the broker refused %s", filter, NULL);
}

// A place for a module not listed, subscribed to: a free one, else the one of a
// module whose session is closed (its orders that still come find nobody, as
// before). -1: PlayGuard's own, an unusable name, or every place is open.
static int relay_add(SyncEngine *e, const char *module)
{
    if (!module || !*module || strlen(module) >= SYNC_RELAY_MODULE_MAX || !strcmp(module, SYNC_MODULE)) return -1;
    size_t at = e->n_relay_modules;
    if (at < SYNC_RELAY_MODULES) e->n_relay_modules++;
    else
        for (at = 0; at < SYNC_RELAY_MODULES && e->relay_open[at]; at++) {}
    if (at >= SYNC_RELAY_MODULES) return -1;
    snprintf(e->relay_modules[at], SYNC_RELAY_MODULE_MAX, "%s", module);
    BL_TRACE(BL_LOG_DEBUG, "sync", "relaying for the module %.20s", module);
    relay_subscribe(e, at);
    return (int)at;
}

void sync_engine_relay_sync(SyncEngine *e, const SyncRelayModule *open, size_t n_open)
{
    bool was_open[SYNC_RELAY_MODULES];
    char was_module[SYNC_RELAY_MODULES][SYNC_RELAY_MODULE_MAX];
    char was_version[SYNC_RELAY_MODULES][SYNC_VERSION_MAX];
    for (size_t i = 0; i < SYNC_RELAY_MODULES; i++) {
        was_open[i] = e->relay_open[i];
        memcpy(was_module[i], e->relay_modules[i], sizeof(was_module[i]));
        memcpy(was_version[i], e->relay_versions[i], sizeof(was_version[i]));
        e->relay_open[i] = false;
    }
    // Those listed first, so that a new one never takes the place of an open one.
    for (size_t i = 0; open && i < n_open; i++) {
        const int at = relay_find(e, open[i].name);
        if (at >= 0) e->relay_open[at] = true;
    }
    for (size_t i = 0; open && i < n_open; i++) {
        int at = relay_find(e, open[i].name);
        // Listed already, but opened again: its retained orders were dropped
        // while it was closed, so they are asked for again.
        const bool again = at >= 0 && (!was_open[at] || e->relay_sessions[at] != open[i].session);
        if (at < 0) at = relay_add(e, open[i].name);
        if (at < 0) continue;
        e->relay_open[at] = true;
        e->relay_sessions[at] = open[i].session;
        if (again) relay_subscribe(e, (size_t)at);
        snprintf(e->relay_versions[at], sizeof(e->relay_versions[at]), "%s", open[i].version);
    }
    for (size_t i = 0; i < SYNC_RELAY_MODULES; i++) {
        const bool other = strcmp(was_module[i], e->relay_modules[i]) != 0;
        if (e->relay_open[i] != was_open[i] ||
            (e->relay_open[i] && (other || strcmp(was_version[i], e->relay_versions[i])))) {
            BL_TRACE(BL_LOG_DEBUG, "sync", "relay module %.20s %s (version %.47s)", e->relay_modules[i],
                     e->relay_open[i] ? "opened" : "closed", e->relay_versions[i]);
            e->want_capabilities = true;
        }
    }
}

void sync_engine_set_module(SyncEngine *e, bool on)
{
    if (e->no_module == !on) return;
    BL_TRACE(BL_LOG_DEBUG, "sync", "PlayGuard's module turned %s", on ? "on" : "off");
    e->no_module = !on;
    e->want_capabilities = true;
    if (!on) e->want_clear = true;
    if (on) {
        // Everything of PlayGuard's again, and its orders back from the broker.
        e->want_state = e->want_activity = e->want_discovery = e->want_names = true;
        if (bl_session_online(&e->session) && subscribe(e) < 0) bl_session_lost(&e->session);
    }
}

void sync_engine_replay_orders(SyncEngine *e)
{
    bl_session_woke(&e->session);
    if (bl_session_online(&e->session) && subscribe(e) < 0) bl_session_lost(&e->session);
    mirror(e);
}

static void ask_the_rest(SyncEngine *e)
{
    if (!e->more_orders || !e->more_room) return;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id) return;
    e->more_orders = e->more_room = false;
    sync_engine_replay_orders(e);
}

int sync_engine_step(SyncEngine *e, int max_wait_ms)
{
    bl_session_woke(&e->session);
    ask_tick(e);
    // Expired or answered: the document follows at once.
    if (e->ask && e->ask->changes != e->ask_seen) {
        e->ask_seen = e->ask->changes;
        e->want_state = true;
    }
    if (!e->conf.enabled || sync_conf_problem(&e->conf)) {
        if (e->session.mqtt.open) {
            BL_TRACE(BL_LOG_INFO, "sync", "link off: %s", e->conf.enabled ? sync_conf_problem(&e->conf) : "turned off in the settings");
            sync_engine_stop(e);
        }
        e->session.status.state = BlLink_Off;
        snprintf(e->session.status.error, sizeof(e->session.status.error), "%s",
                 e->conf.enabled ? sync_conf_problem(&e->conf) : "");
        mirror(e);
        return max_wait_ms;
    }

    bool connected = false;
    const int sleep = bl_session_connect_due(&e->session, max_wait_ms, &connected);
    mirror(e);
    if (sleep >= 0) return sleep;
    if (connected) {
        memset(e->waiting, 0, sizeof(e->waiting));
        sync_engine_sync_now(e);
        e->next_state_ms = 0;
        e->next_activity_ms = 0;
        e->connected_ms = e->now_ms();
        logf_(e, "remote link: online (%s, MQTT %s)", e->conf.host,
              e->session.mqtt.version == MQTT_V5 ? "5.0" : "3.1.1");
    }

    settle_done(e);
    process_orders(e);
    ask_the_rest(e);
    if (bl_session_online(&e->session)) publish_due(e);
    if (!bl_session_check(&e->session)) {
        mirror(e);
        return 0;
    }

    // Wait for the broker, but not past the next thing due.
    uint64_t wait = (uint64_t)(max_wait_ms > 0 ? max_wait_ms : 0);
    const uint64_t t = e->now_ms();
    if (e->next_state_ms > t && e->next_state_ms - t < wait) wait = e->next_state_ms - t;
    if (e->want_state || e->want_discovery || e->want_activity) wait = 0;
    for (size_t i = 0; i < SYNC_QUEUE_MAX; i++)
        if (e->queue[i].id && !e->queue[i].in_flight) wait = wait > 100 ? 100 : wait;
    bl_session_poll(&e->session, (int)wait);
    mirror(e);
    return 0;
}
