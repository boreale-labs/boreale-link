// Host tests for the sync engine's orders against the session tests' fake
// broker: a retained order is delivered when the console comes back, and an
// additive one (extra time, a press) that waited longer than its delay is
// not carried out, is cleared on the broker and is reported as expired; a
// live one, a setting and a plain-text one are not touched; the delay and the
// console's clock tolerance hold. An order done whose clearing was lost with
// the connection is not carried out a second time.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../session/fake_broker.h"
#include "sync_engine.h"
#include "sync_entities.h"
#include "sync_state.h"

#define BASE "boreale/0a1b2c3d"
#define SET(e) BASE "/playguard/" e "/set"

// The engine's neighbours that need the console's service layer (libnx) are
// replaced by the few lines it uses of them: the topics as sync_discovery.c
// maps them, and a event document with what these tests read.
bool sync_topic_is_device(const char *sub)
{
    return !strcmp(sub, "availability") || !strcmp(sub, "capabilities") || !strcmp(sub, "system") ||
           !strcmp(sub, "integration") || !strcmp(sub, "notices") || !strncmp(sub, "icon/", 5);
}

size_t sync_topic_sub(const char *sub, char *out, size_t cap)
{
    const int n = sync_topic_is_device(sub) ? snprintf(out, cap, "%s", sub) : snprintf(out, cap, SYNC_MODULE "/%s", sub);
    return n < 0 || (size_t)n >= cap ? 0 : (size_t)n;
}

size_t sync_discovery_topic(const SyncConf *conf, char *out, size_t cap)
{
    (void)conf; (void)out; (void)cap;
    return 0;   // no discovery: nothing to publish or clear
}

size_t sync_discovery_build(const SyncDiscovery *d, char *out, size_t cap)
{
    (void)d; (void)out; (void)cap;
    return 0;
}

const SyncEntity *sync_entities(size_t *count)
{
    *count = 0;
    return NULL;
}

size_t sync_capabilities_build(const char *sw_version, bool switch2, bool playguard, bool group_confirm, const SyncRelayModule *relayed, size_t n_relayed,
                               char *out, size_t cap)
{
    (void)sw_version; (void)switch2; (void)playguard; (void)group_confirm; (void)relayed; (void)n_relayed;
    return (size_t)snprintf(out, cap, "{}");
}

size_t sync_event_build(const char *source, uint64_t ts, const char *event_type, const char *entity, const char *payload,
                        SyncReason reason, bool rc_set, uint32_t rc, char *out, size_t cap)
{
    (void)source; (void)ts; (void)rc_set; (void)rc;
    return (size_t)snprintf(out, cap, "{\"type\":\"%s\",\"entity\":\"%s\",\"reason\":\"%s\",\"payload\":%s%s%s}", event_type, entity,
                            sync_reason_name(reason), payload ? "\"" : "", payload ? payload : "null", payload ? "\"" : "");
}

size_t sync_notice_build(const char *source, uint64_t ts, const SyncNotice *n, char *out, size_t cap)
{
    (void)source; (void)ts; (void)n; (void)out; (void)cap;
    return 0;
}

static struct {
    uint64_t posix;       // the console's clock (0 unknown)
    int      orders;
    char     entity[SYNC_ENTITY_MAX], payload[SYNC_PAYLOAD_MAX];
    bool     retained;
    bool     loses_wifi;  // the connection dies, unnoticed, while the order is carried out
    bool     later;       // the order is taken, its outcome told later (id)
    uint32_t id;
    bool     closes;      // the broker closes while the order is carried out
} host;

static int state_ts;   // > 0: the state document is {"ts":<state_ts++>,...}; its moving fields are only the clock's

static size_t h_state(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    if (state_ts <= 0) return 0;
    const int n = snprintf(out, cap, "{\"schema\":1,\"ts\":%d,\"limits\":[60,60]}", state_ts++);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static bool h_order(void *ctx, uint32_t id, const SyncIntent *in, const char *entity, const char *payload, bool retained,
                    SyncOutcome *out)
{
    (void)ctx; (void)in;
    host.orders++;
    host.id = id;
    if (host.loses_wifi) broker.deaf = true;
    if (host.closes) broker_drop(true);
    snprintf(host.entity, sizeof(host.entity), "%s", entity);
    snprintf(host.payload, sizeof(host.payload), "%s", payload);
    host.retained = retained;
    if (host.later) return false;
    out->applied = true;
    return true;
}

static uint64_t h_posix(void *ctx)
{
    (void)ctx;
    return host.posix;
}

static SyncEngine eng;
static SyncConf   conf;

static void setup(uint64_t posix, unsigned ttl_min)
{
    broker_reset();
    memset(&host, 0, sizeof(host));
    host.posix = posix;
    sync_conf_defaults(&conf);
    conf.enabled = true;
    conf.policy = SyncPolicy_Auto;
    snprintf(conf.host, sizeof(conf.host), "broker.lan");
    snprintf(conf.username, sizeof(conf.username), "parent");
    snprintf(conf.console_id, sizeof(conf.console_id), "0a1b2c3d");
    conf.order_ttl_min = (uint16_t)ttl_min;
}

static void start(void)
{
    const BlIo io = { NULL, io_open, io_write, io_read, io_close };
    const SyncHost h = { .state = h_state, .order = h_order, .now_posix = h_posix };
    sync_engine_init(&eng, &conf, io, &h, clock_ms, "agent", "test");
}

static void turns(int n)
{
    for (int i = 0; i < n; i++) {
        const int sleep = sync_engine_step(&eng, 50);
        if (sleep > 0) now += (uint64_t)sleep;
    }
}

// An order that waited on the broker while the console was away.
static void retained_order(const char *topic, const char *payload)
{
    broker_publish(topic, payload, strlen(payload), true);
}

static bool cleared(const char *topic)
{
    const Message *m = find_retained(topic);
    return !m || m->len == 0;
}

#define T0 1764797000ULL

static void test_expired(void)
{
    // Sent 3 days ago: extra time, "no more play today" and a button press are dropped.
    setup(T0 + 3 * 86400, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    retained_order(SET("stop_today"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"PRESS\"}");
    retained_order(SET("add_bonus_time_30"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"PRESS\"}");
    start();
    turns(6);
    CHECK(sync_engine_online(&eng));
    CHECK(host.orders == 0);
    CHECK(cleared(SET("add_bonus_time")) && cleared(SET("stop_today")) && cleared(SET("add_bonus_time_30")));
    CHECK(eng.status.rejected == 3 && strstr(eng.status.last_result, ": expired"));
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "command_rejected") && strstr(ev->payload, "\"expired\""));
}

// An order's text is told back only when it is one this engine reads.
static void test_refused_text_not_told(void)
{
    setup(T0, 30);
    start();
    turns(6);
    broker_publish(SET("panel_settings"), "{\"vapid_private\":\"zz-not-a-real-one\"}", 37, false);
    turns(6);
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "\"panel_settings\"") && strstr(ev->payload, "\"payload\":null"));
    CHECK(ev && !strstr(ev->payload, "zz-not"));
    // A known order with a value that is not one, and an envelope that is not read.
    broker_publish(SET("limit_mon"), "zz-not-a-real-one", 17, false);
    turns(6);
    ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "\"payload\":null") && !strstr(ev->payload, "zz-not"));
    broker_publish(SET("profile"), "{\"schema\":99,\"k\":\"zz-not\"}", 26, false);
    turns(6);
    ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "command_rejected") && !strstr(ev->payload, "zz-not"));
}

static void test_fresh_and_exempt(void)
{
    // Ten minutes old: still wanted.
    setup(T0 + 600, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1 && !strcmp(host.entity, "add_bonus_time") && !strcmp(host.payload, "45") && host.retained);
    CHECK(cleared(SET("add_bonus_time")));

    // Days old, but a setting: retained without a delay; and a plain-text one-shot has no stamp to judge by.
    setup(T0 + 3 * 86400, 30);
    retained_order(SET("limit_mon"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"90\"}");
    retained_order(SET("add_bonus_time_60"), "PRESS");
    start();
    turns(8);
    now += 10000;   // limits wait for a pause before they are applied
    turns(4);
    CHECK(host.orders == 2);
    CHECK(eng.status.rejected == 0);

    // A newer envelope is refused, not guessed at.
    setup(T0, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":2,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 0 && eng.status.rejected == 1);
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "\"invalid\""));
}

static void test_delay_and_clock(void)
{
    // The delay is a setting: 60 minutes keeps a 40-minute-old order, 0 keeps any.
    setup(T0 + 40 * 60, 60);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    setup(T0 + 3 * 86400, 0);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);

    // The console's clock unknown, or behind the sender's by hours (the stamp
    // is in its future): its age cannot be told, the order is refused and
    // cleared on the broker, with the reason published.
    setup(0, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 0 && eng.status.rejected == 1 && cleared(SET("add_bonus_time")));
    CHECK(strstr(eng.status.last_result, ": clock_unknown"));
    const Message *ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "command_rejected") && strstr(ev->payload, "\"clock_unknown\""));
    setup(T0 - 7200, 30);
    retained_order(SET("stop_today"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"PRESS\"}");
    start();
    turns(6);
    CHECK(host.orders == 0 && eng.status.rejected == 1 && cleared(SET("stop_today")));
    CHECK(strstr(eng.status.last_result, ": clock_behind"));
    ev = last_on(BASE "/playguard/event");
    CHECK(ev && strstr(ev->payload, "\"clock_behind\""));
    // Within the tolerance behind: kept.
    setup(T0 - 200, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    // order_ttl_min = 0 turns every clock check off: an unknown or late clock keeps the order.
    setup(0, 0);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    setup(T0 - 7200, 0);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
    // A setting, a plain-text one-shot (no stamp) and a live order are not judged by the clock.
    setup(0, 30);
    retained_order(SET("limit_mon"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"90\"}");
    retained_order(SET("add_bonus_time_60"), "PRESS");
    start();
    turns(8);
    now += 10000;
    turns(4);
    CHECK(host.orders == 2 && eng.status.rejected == 0);
    // A little ahead of the sender's (within the tolerance): kept.
    setup(T0 + 30 * 60 + 200, 30);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    turns(6);
    CHECK(host.orders == 1);
}

static void test_live(void)
{
    // An order sent while the console is online arrives live (not retained): fresh whatever its stamp says.
    setup(T0 + 3 * 86400, 30);
    start();
    turns(6);
    CHECK(sync_engine_online(&eng));
    const char *p = "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}";
    broker_publish(SET("add_bonus_time"), p, strlen(p), false);
    turns(6);
    CHECK(host.orders == 1 && !host.retained && !strcmp(host.payload, "45"));
}

static size_t count_logged(const char *topic)
{
    size_t n = 0;
    for (size_t i = 0; i < broker.n_log; i++)
        if (!strcmp(broker.log[i].topic, topic)) n++;
    return n;
}

// A state that differs only by its `ts` is not sent again before the 5-minute
// heartbeat; a real change goes out at once.
static void test_heartbeat(void)
{
    setup(T0, 30);
    state_ts = 1000;
    start();
    turns(6);
    const size_t first = count_logged(BASE "/playguard/state");
    CHECK(first >= 1);
    // 4 minutes of polls (poll_s each): the clock moved, nothing else did.
    const uint64_t until = now + 240000ULL;
    while (now < until) { now += 1000; turns(1); }
    CHECK(count_logged(BASE "/playguard/state") == first);
    // Past the heartbeat: one more, so that Home Assistant sees the console alive.
    const uint64_t beat = now + 120000ULL;
    while (now < beat) { now += 1000; turns(1); }
    CHECK(count_logged(BASE "/playguard/state") > first);
    state_ts = 0;
}

// The connection died without a word: noticed, then made again.
static void reconnect(void)
{
    host.loses_wifi = false;
    broker_drop(true);
    broker.deaf = false;
    now += 120000;
    turns(4);
    now += 120000;
    turns(8);
}

// The order is carried out, then clearing it on the broker is lost with the
// connection: it comes back at the next one, and must not be carried out
// again, only cleared.
static void test_clear_lost(void)
{
    static const char *const ORDERS[][2] = {
        { SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}" },
        { SET("add_bonus_time_30"), "PRESS" },   // Home Assistant's own button: no stamp
        { SET("limit_mon"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"90\"}" },
    };
    for (size_t i = 0; i < sizeof(ORDERS) / sizeof(ORDERS[0]); i++) {
        setup(T0 + 60, 30);
        start();
        turns(6);
        host.loses_wifi = true;
        retained_order(ORDERS[i][0], ORDERS[i][1]);
        turns(6);
        now += 10000;   // limits wait for a pause
        turns(4);
        CHECK(host.orders == 1 && !cleared(ORDERS[i][0]));
        reconnect();
        CHECK(sync_engine_online(&eng));
        CHECK(host.orders == 1);
        CHECK(cleared(ORDERS[i][0]));
        // The same press later is a new one: live, or kept while the console slept.
        retained_order(ORDERS[i][0], ORDERS[i][1]);
        turns(6);
        now += 10000;
        turns(4);
        CHECK(host.orders == 2 && cleared(ORDERS[i][0]));
        broker_drop(true);
        retained_order(ORDERS[i][0], ORDERS[i][1]);
        reconnect();
        now += 10000;
        turns(4);
        CHECK(host.orders == 3 && cleared(ORDERS[i][0]));
    }

    // Another order for the same entity took its place meanwhile: carried out.
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.loses_wifi = true;
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    turns(6);
    CHECK(host.orders == 1);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797050,\"value\":\"45\"}");
    reconnect();
    CHECK(host.orders == 2 && cleared(SET("add_bonus_time")));

    // Only the broker's answer was lost, the order was cleared: the same
    // plain press, much later, is a new one.
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.loses_wifi = true;
    retained_order(SET("add_bonus_time_30"), "PRESS");
    turns(6);
    broker_publish(SET("add_bonus_time_30"), "", 0, true);
    reconnect();
    now += 60000;
    turns(4);
    broker_drop(true);
    retained_order(SET("add_bonus_time_30"), "PRESS");
    reconnect();
    CHECK(host.orders == 2 && cleared(SET("add_bonus_time_30")));
}

// The outcome comes while the console is offline (the console was still being
// written to when the connection fell).
// More orders waiting on the broker than the queue holds: the others follow.
static void test_more_than_the_queue(void)
{
    setup(T0 + 60, 30);
    char topic[SYNC_QUEUE_MAX + 4][64];
    for (int i = 0; i < SYNC_QUEUE_MAX + 4; i++) {
        snprintf(topic[i], sizeof(topic[i]), "%s%d", SET("x"), i);
        char *set = strstr(topic[i], "x/set");
        snprintf(set, sizeof(topic[i]) - (size_t)(set - topic[i]), "x%d/set", i);
        retained_order(topic[i], "1");
    }
    start();
    turns(40);
    CHECK(eng.status.dropped > 0 && sync_engine_online(&eng));
    for (int i = 0; i < SYNC_QUEUE_MAX + 4; i++) CHECK(cleared(topic[i]));
}

static void test_done_offline(void)
{
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.later = true;
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    turns(6);
    CHECK(host.orders == 1);
    broker_drop(true);
    turns(1);
    CHECK(!sync_engine_online(&eng));
    SyncOutcome out;
    sync_outcome_init(&out);
    out.applied = true;
    sync_engine_order_done(&eng, host.id, &out);
    CHECK(!strcmp(eng.status.last_result, "add_bonus_time: applied"));
    host.later = false;
    reconnect();
    CHECK(host.orders == 1 && cleared(SET("add_bonus_time")));
}

// The loss is noticed while the outcome is told: every order of the group is
// done all the same.
static void test_lost_while_told(void)
{
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.closes = true;
    retained_order(SET("limit_mon"), "90");
    retained_order(SET("limit_tue"), "80");
    turns(6);
    now += 10000;
    turns(4);
    CHECK(host.orders == 1);
    CHECK(!strcmp(eng.status.last_result, "limit_mon: applied") || !strcmp(eng.status.last_result, "limit_tue: applied"));
    host.closes = false;
    reconnect();
    now += 10000;
    turns(4);
    CHECK(host.orders == 1 && cleared(SET("limit_mon")) && cleared(SET("limit_tue")));
}

// What the host keeps of the orders done, over a restart of the console.
static char   kept_text[SYNC_DONE_TEXT_MAX];
static char   kept_lines[64];

static size_t save_done(const char *was)
{
    BlKvFile f;
    bl_kv_file_init(&f, kept_lines, sizeof(kept_lines));
    SyncEngine *e = calloc(1, sizeof(*e));
    sync_engine_done_parse(e, &f, was, strlen(was));
    free(e);
    return sync_engine_done_write(&eng, &f, kept_text, sizeof(kept_text));
}

// The console restarts before the broker took the clearing: only cleared.
static void test_done_before_a_restart(void)
{
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.loses_wifi = true;
    const uint32_t before = eng.done_changes;
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    retained_order(SET("add_bonus_time_30"), "PRESS");
    turns(6);
    CHECK(host.orders == 2 && eng.done_changes != before);
    CHECK(save_done("schema=1\nlater=7\n") > 0 && strstr(kept_text, "later=7\n") && strstr(kept_text, "done=add_bonus_time ") &&
          strstr(kept_text, "done=add_bonus_time_30 "));

    broker_drop(true);
    start();   // another process
    BlKvFile f;
    bl_kv_file_init(&f, kept_lines, sizeof(kept_lines));
    sync_engine_done_parse(&eng, &f, kept_text, strlen(kept_text));
    reconnect();
    CHECK(host.orders == 2);
    CHECK(cleared(SET("add_bonus_time")) && cleared(SET("add_bonus_time_30")));
    // The broker confirmed: nothing is kept, the same press is a new one.
    turns(4);
    CHECK(save_done("") > 0 && !strstr(kept_text, "done="));

    // A newer file, an unreadable line, no file.
    CHECK(save_done("schema=2\ndone=add_bonus_time 1 1\n") == 0);
    static const char odd[] = "schema=1\ndone=\ndone=x\ndone=limit_mon 0000abcd 12\n";
    sync_engine_done_parse(&eng, &f, odd, sizeof(odd) - 1);
    CHECK(!strcmp(eng.done[0].entity, "limit_mon") && eng.done[0].hash == 0xabcd && eng.done[0].ts == 12 && !eng.done[1].entity[0]);
    sync_engine_done_parse(&eng, &f, "", 0);
    CHECK(!eng.done[0].entity[0]);

    // The longest there can be fits.
    for (int i = 0; i < SYNC_QUEUE_MAX; i++) {
        memset(eng.done[i].entity, 'a', sizeof(eng.done[i].entity) - 1);
        eng.done[i].hash = UINT32_MAX;
        eng.done[i].ts = INT64_MIN;
    }
    CHECK(save_done("") > 0);
}

// The link stopped and started again with another stream (TLS turned on, the
// agent asked to leave): the order PlayGuard still holds keeps its id, the
// next one does not take it.
static void test_restarted_engine(void)
{
    setup(T0 + 60, 30);
    start();
    turns(6);
    host.later = true;
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    turns(6);
    const uint32_t first = host.id;
    CHECK(host.orders == 1);
    sync_engine_stop(&eng);
    conf.tls = !conf.tls;
    const BlIo io = { NULL, io_open, io_write, io_read, io_close };
    sync_engine_restart(&eng, &conf, io);
    turns(8);
    CHECK(sync_engine_online(&eng) && host.orders == 1);
    retained_order(SET("console_lock"), "ON");
    turns(6);
    CHECK(host.orders == 2 && host.id != first);
    SyncOutcome out;
    sync_outcome_init(&out);
    out.applied = true;
    sync_engine_order_done(&eng, first, &out);
    turns(2);
    CHECK(cleared(SET("add_bonus_time")) && !cleared(SET("console_lock")));
}

// ---- the linked consoles ----

static struct {
    int  cards, states, avails;
    int  days, todays, names, wants, answers;   // the play time the linked consoles give each other
    char last_console[SYNC_ID_LEN + 1];
    char last[256];
    char card[256];   // this console's card ("" none)
} grp;

static size_t h_group(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    const int n = snprintf(out, cap, "%s", grp.card);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static void h_peer(void *ctx, const char *console, SyncPeerDoc what, const char *payload, size_t len)
{
    (void)ctx;
    if (what == SyncPeerDoc_Group) grp.cards++;
    else if (what == SyncPeerDoc_State) grp.states++;
    else if (what == SyncPeerDoc_Availability) grp.avails++;
    else if (what == SyncPeerDoc_Day) grp.days++;
    else if (what == SyncPeerDoc_Activity) grp.todays++;
    else if (what == SyncPeerDoc_Names) grp.names++;
    else if (what == SyncPeerDoc_Want) grp.wants++;
    else if (what == SyncPeerDoc_Days) grp.answers++;
    snprintf(grp.last_console, sizeof(grp.last_console), "%s", console);
    snprintf(grp.last, sizeof(grp.last), "%.*s", (int)len, payload);
}

static void publish_text(const char *topic, const char *payload)
{
    broker_publish(topic, payload, strlen(payload), true);
}

static void test_group(void)
{
    setup(T0, 0);
    memset(&grp, 0, sizeof(grp));
    snprintf(grp.card, sizeof(grp.card), "{\"schema\":1,\"name\":\"Living room\",\"members\":[]}");
    char topic[160], own[160];
    // Two other consoles are on the broker; this console's own card of before is there too.
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/playguard/group", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1,\"name\":\"Bedroom\"}");
    snprintf(topic, sizeof(topic), "%s/0c0c0c0c/playguard/group", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1,\"name\":\"Kitchen\"}");
    snprintf(own, sizeof(own), "%s/0a1b2c3d/playguard/group", conf.topic_prefix);
    publish_text(own, "{\"schema\":1,\"name\":\"Old name\"}");
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/playguard/state", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1,\"timer\":{\"used_min\":35}}");
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/availability", conf.topic_prefix);
    publish_text(topic, "online");

    const BlIo io = { NULL, io_open, io_write, io_read, io_close };
    const SyncHost h = { .state = h_state, .order = h_order, .now_posix = h_posix, .group = h_group, .peer = h_peer };
    sync_engine_init(&eng, &conf, io, &h, clock_ms, "agent", "test");
    state_ts = 1;
    turns(6);
    CHECK(sync_engine_online(&eng));
    // Every other console's card came, not this console's own; nobody is followed yet.
    CHECK(grp.cards == 2 && grp.states == 0 && grp.avails == 0);
    // This console's card is on the broker, retained.
    const Message *m = find_retained(own);
    CHECK(m && m->len == strlen(grp.card) && !memcmp(m->payload, grp.card, m->len));
    // The same card is not sent again at each state; a changed one is.
    const size_t sent = count_logged(own);
    sync_engine_state_changed(&eng);
    turns(3);
    CHECK(count_logged(own) == sent);
    snprintf(grp.card, sizeof(grp.card), "{\"schema\":1,\"name\":\"Living room\",\"id\":\"g1\",\"members\":[{\"id\":\"0b0b0b0b\",\"state\":\"asked\"}]}");
    sync_engine_group_changed(&eng);
    turns(3);
    CHECK(count_logged(own) == sent + 1);
    m = find_retained(own);
    CHECK(m && strstr(m->payload, "\"asked\""));

    // A card that changes while connected comes at once.
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/playguard/group", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1,\"id\":\"g1\",\"members\":[{\"id\":\"0a1b2c3d\",\"state\":\"linked\"}]}");
    turns(2);
    CHECK(grp.cards == 3 && !strcmp(grp.last_console, "0b0b0b0b") && strstr(grp.last, "\"linked\""));

    // The linked console is followed: its state and availability come (retained), and then live.
    const char ids[1][SYNC_ID_LEN + 1] = { "0b0b0b0b" };
    sync_engine_group_follow(&eng, ids, 1);
    turns(3);
    CHECK(grp.states == 1 && grp.avails == 1);
    sync_engine_group_follow(&eng, ids, 1);   // the same: nothing subscribed again
    turns(2);
    CHECK(grp.states == 1 && grp.avails == 1);
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/availability", conf.topic_prefix);
    publish_text(topic, "offline");
    turns(2);
    CHECK(grp.avails == 2 && !strcmp(grp.last, "offline"));
    // A console not followed is not listened to beyond its card.
    snprintf(topic, sizeof(topic), "%s/0c0c0c0c/playguard/state", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1}");
    snprintf(topic, sizeof(topic), "%s/0c0c0c0c/availability", conf.topic_prefix);
    publish_text(topic, "online");
    turns(2);
    CHECK(grp.states == 1 && grp.avails == 2);
    // Its play time comes too: today's, each finished day, its names; and what it
    // asks or answers this console, never what it tells another one.
    static const char *const SUBS[] = { "playguard/activity", "playguard/activity/2026-12-27", "playguard/activity/2026-12-28", "playguard/names",
                                        "playguard/0a1b2c3d/want", "playguard/0a1b2c3d/days", "playguard/0c0c0c0c/want",
                                        "playguard/0c0c0c0c/days", "playguard/week", "playguard/0a1b2c3d/later" };
    for (size_t i = 0; i < sizeof(SUBS) / sizeof(SUBS[0]); i++) {
        snprintf(topic, sizeof(topic), "%s/0b0b0b0b/%s", conf.topic_prefix, SUBS[i]);
        publish_text(topic, "{\"schema\":1}");
    }
    turns(4);
    CHECK(grp.todays == 1 && grp.days == 2 && grp.names == 1 && grp.wants == 1 && grp.answers == 1);
    CHECK(grp.states == 1 && grp.avails == 2 && grp.cards == 3);
    // A day larger than the 4096 bytes an older version received comes whole.
    static char big[6000];
    memset(big, ' ', sizeof(big) - 1);
    memcpy(big, "{\"schema\":1", 11);
    big[sizeof(big) - 2] = '}';
    snprintf(topic, sizeof(topic), "%s/0b0b0b0b/playguard/activity/2026-12-26", conf.topic_prefix);
    publish_text(topic, big);
    turns(3);
    CHECK(grp.days == 3);
    // Orders still arrive beside the group's topics.
    snprintf(topic, sizeof(topic), "%s/0a1b2c3d/playguard/stop_today/set", conf.topic_prefix);
    retained_order(topic, "PRESS");
    turns(4);
    CHECK(host.orders == 1);

    // A new connection subscribes to the followed consoles again and publishes the card again.
    const int cards = grp.cards, states = grp.states;
    reconnect();
    turns(6);
    CHECK(sync_engine_online(&eng));
    CHECK(grp.cards == cards + 2 && grp.states == states + 1);
    CHECK(count_logged(own) == sent + 2);

    // A broker whose access list refuses the cards keeps the link.
    snprintf(broker.deny, sizeof(broker.deny), "%s/+/playguard/group", conf.topic_prefix);
    const int before = grp.cards;
    reconnect();
    turns(6);
    CHECK(sync_engine_online(&eng) && grp.cards == before);
    broker.deny[0] = '\0';

    // Without PlayGuard's module the card leaves the broker and nobody is listened to.
    sync_engine_set_module(&eng, false);
    turns(4);
    CHECK(cleared(own));
    const int quiet = grp.cards;
    snprintf(topic, sizeof(topic), "%s/0c0c0c0c/playguard/group", conf.topic_prefix);
    publish_text(topic, "{\"schema\":1,\"name\":\"Kitchen again\"}");
    turns(2);
    CHECK(grp.cards == quiet);
    state_ts = 0;
}

// Four places for the relayed modules: a fifth takes the one of a closed one.
static void test_relay_places(void)
{
    setup(T0, 60);
    start();
    turns(4);
    CHECK(sync_engine_online(&eng));
    SyncRelayModule m[2] = { { "one", "1", 1 }, { "two", "1", 2 } };
    sync_engine_relay_sync(&eng, m, 2);
    snprintf(m[0].name, sizeof(m[0].name), "three");
    snprintf(m[1].name, sizeof(m[1].name), "four");
    sync_engine_relay_sync(&eng, m, 2);
    CHECK(eng.n_relay_modules == SYNC_RELAY_MODULES);
    turns(4);
    // "four" stays open while a fifth arrives, listed before it.
    snprintf(m[0].name, sizeof(m[0].name), "five");
    sync_engine_relay_sync(&eng, m, 2);
    CHECK(eng.want_capabilities);
    bool five = false, four = false;
    for (size_t i = 0; i < eng.n_relay_modules; i++) {
        five = five || (eng.relay_open[i] && !strcmp(eng.relay_modules[i], "five"));
        four = four || (eng.relay_open[i] && !strcmp(eng.relay_modules[i], "four"));
    }
    CHECK(five && four && eng.n_relay_modules == SYNC_RELAY_MODULES);
    turns(4);
    char filter[160];
    snprintf(filter, sizeof(filter), "%s/five/x/set", eng.base);
    uint8_t qos = 0;
    CHECK(subscribed(filter, &qos));
}

static int public_broker(const BlIo *io)
{
    (void)io;
    return 0;
}

static int s_relayed;
static void h_relay(void *ctx, const char *rel, const void *payload, size_t len, bool retained)
{
    (void)ctx; (void)payload; (void)len;
    if (!strcmp(rel, "asktime/answer/set") && retained) s_relayed++;
}

// A module opened again is subscribed to again: the order the broker kept
// while it was closed comes back.
static void test_relay_reopened(void)
{
    setup(T0, 60);
    start();
    turns(4);
    eng.host.relay = h_relay;
    SyncRelayModule m = { "asktime", "1", 1 };
    s_relayed = 0;
    sync_engine_relay_sync(&eng, &m, 1);
    turns(4);
    sync_engine_relay_sync(&eng, NULL, 0);
    char topic[160];
    snprintf(topic, sizeof(topic), "%s/asktime/answer/set", eng.base);
    publish_text(topic, "{\"ts\":1}");   // live, dropped by a closed app
    turns(4);
    CHECK(s_relayed == 0);
    m.session = 2;
    sync_engine_relay_sync(&eng, &m, 1);
    turns(4);
    CHECK(s_relayed == 1);
    sync_engine_relay_sync(&eng, &m, 1);   // still the same one
    turns(4);
    CHECK(s_relayed == 1);
    // Closed and opened again between two turns of the agent.
    m.session = 3;
    sync_engine_relay_sync(&eng, &m, 1);
    turns(4);
    CHECK(s_relayed == 2);
}

static void test_public_clear_broker(void)
{
    // A delay turned off: a public broker without TLS has one all the same.
    setup(T0 + 3 * 86400, 0);
    retained_order(SET("add_bonus_time"), "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}");
    start();
    eng.broker_local = public_broker;
    turns(6);
    CHECK(sync_engine_guarded(&eng) && sync_conf_policy(&eng.conf) == SyncPolicy_Ask);
    CHECK(host.orders == 0 && cleared(SET("add_bonus_time")));

    // An order done is not taken again, sent live once more by whoever is on the way.
    setup(T0 + 60, 30);
    start();
    eng.broker_local = public_broker;
    turns(6);
    static const char ONCE[] = "{\"schema\":1,\"ts\":1764797000,\"value\":\"45\"}";
    retained_order(SET("add_bonus_time"), ONCE);
    turns(6);
    CHECK(host.orders == 1);
    turns(6);   // the clear's echo came back
    broker_publish(SET("add_bonus_time"), ONCE, strlen(ONCE), false);
    turns(6);
    CHECK(host.orders == 1);

    // With TLS, or a broker of the local network, nothing changes.
    setup(T0 + 60, 30);
    conf.tls = true;
    start();
    eng.broker_local = public_broker;
    turns(6);
    CHECK(!sync_engine_guarded(&eng) && sync_conf_policy(&eng.conf) == SyncPolicy_Auto);
}

// ---- the child's time request (sync_ask.h) ----

#define ASK_DOC   BASE "/playguard/time_request"
#define ANSWER    SET("time_request_answer")

static SyncAsk ask;

static void setup_ask(void)
{
    setup(T0, 30);
    conf.time_requests = true;
    conf.policy = SyncPolicy_Ask;
    start();
    sync_ask_init(&ask);
    sync_engine_set_ask(&eng, &ask);
    turns(6);
}

static void answer(int minutes, const char *id)
{
    char p[32];
    snprintf(p, sizeof(p), "%s:%d", id, minutes);
    broker_publish(ANSWER, p, strlen(p), false);
    turns(6);
}

static const char *last_event(void)
{
    const Message *ev = last_on(BASE "/playguard/event");
    return ev ? ev->payload : "";
}

static void test_ask_granted(void)
{
    setup_ask();
    CHECK(sync_engine_ask(&eng, 30, false) == SyncAskBlock_NoLimit);
    CHECK(sync_engine_ask(&eng, 3, true) == SyncAskBlock_Invalid);
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_None);
    turns(6);
    const Message *doc = find_retained(ASK_DOC);
    CHECK(doc && strstr(doc->payload, "\"status\":\"pending\"") && strstr(doc->payload, ask.id));
    CHECK(strstr(last_event(), "time_requested") && strstr(last_event(), ":30") && ask.told);
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_Pending);

    answer(20, "00000000");   // not this request
    CHECK(host.orders == 0 && strstr(last_event(), "\"no_request\"") && ask.status == SyncAsk_Pending);

    char id[9];
    strcpy(id, ask.id);
    answer(45, id);
    CHECK(host.orders == 1 && !strcmp(host.entity, "time_request_answer") && sync_engine_order_approved(host.entity));
    CHECK(ask.status == SyncAsk_Granted && ask.granted_min == 45 && cleared(ANSWER));
    doc = find_retained(ASK_DOC);
    CHECK(doc && strstr(doc->payload, "\"status\":\"granted\"") && strstr(doc->payload, "\"granted_min\":45"));
    answer(45, id);   // used once
    CHECK(host.orders == 1 && strstr(last_event(), "\"no_request\""));
}

static void test_ask_refused(void)
{
    setup_ask();
    CHECK(sync_engine_ask(&eng, 15, true) == SyncAskBlock_None);
    char id[9];
    strcpy(id, ask.id);
    answer(0, id);
    CHECK(host.orders == 0 && ask.status == SyncAsk_Declined && strstr(last_event(), "command_applied"));
    CHECK(sync_engine_ask(&eng, 15, true) == SyncAskBlock_Cooldown);

    // Turned off: an answer is refused, the request expires, the document goes.
    now += 400000;
    host.posix += 400;
    CHECK(sync_engine_ask(&eng, 15, true) == SyncAskBlock_None);
    turns(6);
    strcpy(id, ask.id);
    conf.time_requests = false;
    sync_engine_reconfigure(&eng, &conf);
    turns(8);
    CHECK(ask.status == SyncAsk_Expired && cleared(ASK_DOC));
    answer(30, id);
    CHECK(host.orders == 0 && strstr(last_event(), "\"requests_off\""));

    // Publish only: refused like any order.
    setup_ask();
    CHECK(sync_engine_ask(&eng, 15, true) == SyncAskBlock_None);
    conf.policy = SyncPolicy_Off;
    sync_engine_reconfigure(&eng, &conf);
    turns(6);
    strcpy(id, ask.id);
    answer(30, id);
    CHECK(host.orders == 0 && strstr(last_event(), "\"policy_off\""));
}

static void test_ask_other_ways(void)
{
    // Extra time ordered the ordinary way grants the request.
    setup_ask();
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_None);
    broker_publish(SET("add_bonus_time"), "15", 2, false);
    turns(6);
    CHECK(ask.status == SyncAsk_Granted && ask.granted_min == 15);
    // So does time given on the console.
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_None);
    sync_engine_time_given(&eng, 60);
    CHECK(ask.status == SyncAsk_Granted && ask.granted_min == 60);
    // Unanswered for half an hour.
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_None);
    turns(4);
    host.posix += SYNC_ASK_EXPIRE_S;
    turns(6);
    const Message *doc = find_retained(ASK_DOC);
    CHECK(ask.status == SyncAsk_Expired && doc && strstr(doc->payload, "\"status\":\"expired\""));

    // The host still carrying an answer out: a second one is not applied.
    setup_ask();
    CHECK(sync_engine_ask(&eng, 30, true) == SyncAskBlock_None);
    char id[9];
    strcpy(id, ask.id);
    host.later = true;
    answer(30, id);
    CHECK(host.orders == 1 && ask.status == SyncAsk_Pending);
    answer(60, id);
    CHECK(host.orders == 1 && strstr(last_event(), "\"busy\""));
    SyncOutcome out;
    sync_outcome_init(&out);
    out.applied = true;
    sync_engine_order_done(&eng, host.id, &out);
    turns(6);
    CHECK(ask.status == SyncAsk_Granted && ask.granted_min == 30);
}

int main(void)
{
    static Message log[MAX_LOG];
    broker.log = log;
    test_expired();
    test_refused_text_not_told();
    test_fresh_and_exempt();
    test_delay_and_clock();
    test_live();
    test_heartbeat();
    test_clear_lost();
    test_done_offline();
    test_more_than_the_queue();
    test_lost_while_told();
    test_done_before_a_restart();
    test_restarted_engine();
    test_group();
    test_relay_places();
    test_relay_reopened();
    test_public_clear_broker();
    test_ask_granted();
    test_ask_refused();
    test_ask_other_ways();
    return CHECK_DONE("engine: order expiry assertions passed");
}
