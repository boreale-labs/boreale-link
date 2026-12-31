// The version a build carries, whole, through the two IPC services: the fixed
// fields of Hello and Info cut it at 23 characters (their size is frozen), the
// commands beside them carry the rest, and a peer from before them still works.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "agent_core.h"
#include "agent_relay.h"
#include "check.h"

// A full build: 24 characters, one more than the frozen fields hold.
#define FULL "1.10.0-dev.12345+abcdef0"
#define CUT  "1.10.0-dev.12345+abcdef"

static void test_sizes(void)
{
    CHECK(sizeof(FULL) - 1 == 24 && sizeof(FULL) <= AGENT_VERSION_MAX);
    CHECK(AGENT_WIRE_VERSION_MAX == 24 && BL_RELAY_WIRE_VERSION_MAX == 24);
    CHECK(sizeof(AgentHello) == 28 && sizeof(AgentHelloReply) == 44 && sizeof(AgentStatus) == 304);
    CHECK(sizeof(BlRelayHello) == 64 && sizeof(BlRelayInfo) == 32);
    CHECK(AGENT_VERSION_MAX >= 48 && BL_APP_VERSION_MAX >= 48);
}

static uint32_t call(AgentShared *s, uint32_t cmd, AgentCall *c)
{
    return agent_dispatch(s, cmd, c);
}

static void test_pg_agent(void)
{
    static AgentShared s;
    agent_shared_init(&s, FULL);

    // The agent's whole version needs no session.
    char out[AGENT_VERSION_MAX + 8];
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(call(&s, AgentCmd_GetVersion, &c) == 0 && c.buf_out_len == sizeof(FULL) && !strcmp(out, FULL));
    c.buf_out_cap = 5;
    CHECK(call(&s, AgentCmd_GetVersion, &c) == AGENT_RC_BAD_INPUT);

    // Setting the app's version before the session is refused.
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL);
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_NO_SESSION);

    // Hello (the frozen layout): the version of both sides is cut at 23.
    AgentHello h;
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    memcpy(h.version, FULL, sizeof(h.version) - 1);   // what PlayGuard's 24-byte field holds
    AgentHelloReply r;
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &r;
    c.out_cap = sizeof(r);
    CHECK(call(&s, AgentCmd_Hello, &c) == 0 && c.out_len == sizeof(r));
    CHECK(r.accepted == 1 && r.protocol == AGENT_PROTOCOL && !strcmp(r.version, CUT));
    CHECK(!strcmp(s.app_version, CUT));   // an app from before SetAppVersion stays at that

    // SetAppVersion: the whole one, with or without its NUL.
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL);
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, FULL));
    c.buf_len = sizeof(FULL) - 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, FULL));
    c.buf = "1.4.0";
    c.buf_len = 5;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && !strcmp(s.app_version, "1.4.0"));

    // What does not fit, or says nothing, is refused and the version stays.
    char big[AGENT_VERSION_MAX + 1];
    memset(big, '9', sizeof(big));
    c.buf = big;
    c.buf_len = AGENT_VERSION_MAX;   // no room for the NUL
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_TOO_LARGE && !strcmp(s.app_version, "1.4.0"));
    c.buf_len = AGENT_VERSION_MAX - 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == 0 && strlen(s.app_version) == AGENT_VERSION_MAX - 1);
    c.buf = "";
    c.buf_len = 1;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_BAD_INPUT && strlen(s.app_version) == AGENT_VERSION_MAX - 1);
    c.buf = NULL;
    c.buf_len = 0;
    CHECK(call(&s, AgentCmd_SetAppVersion, &c) == AGENT_RC_BAD_INPUT);

    // A short version (a release) goes through Hello alone, as before.
    static AgentShared t;
    agent_shared_init(&t, "1.4.0");
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    snprintf(h.version, sizeof(h.version), "1.4.0");
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &r;
    c.out_cap = sizeof(r);
    CHECK(call(&t, AgentCmd_Hello, &c) == 0 && r.accepted && !strcmp(r.version, "1.4.0") && !strcmp(t.app_version, "1.4.0"));
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(call(&t, AgentCmd_GetVersion, &c) == 0 && !strcmp(out, "1.4.0"));
}

// What PlayGuard pushed goes with its session: the next one starts without
// it, not with the state and the activity of the last time.
static void test_pushed_documents(void)
{
    static AgentShared s;
    agent_shared_init(&s, "1.4.0");
    AgentHello h;
    memset(&h, 0, sizeof(h));
    h.protocol = AGENT_PROTOCOL;
    snprintf(h.version, sizeof(h.version), "1.4.0");
    AgentHelloReply r;
    AgentCall hello, push;
    memset(&hello, 0, sizeof(hello));
    hello.in = &h;
    hello.in_len = sizeof(h);
    hello.out = &r;
    hello.out_cap = sizeof(r);
    memset(&push, 0, sizeof(push));
    push.buf = "{\"schema\":1}";
    push.buf_len = 12;
    CHECK(call(&s, AgentCmd_Hello, &hello) == 0 && r.accepted);
    CHECK(call(&s, AgentCmd_PushState, &push) == 0 && s.state_info.len == 12 && s.state_info.fresh);
    CHECK(call(&s, AgentCmd_PushActivity, &push) == 0 && s.activity_info.len == 12);
    agent_session_closed(&s);
    CHECK(call(&s, AgentCmd_Hello, &hello) == 0 && s.app_session);
    CHECK(s.state_info.len == 0 && !s.state_info.fresh);
    CHECK(s.activity_info.len == 0 && !s.activity_info.fresh);
}

// PlayGuard behind the HOME menu: the orders it has not taken come back.
static void test_background(void)
{
    static AgentShared s;
    agent_shared_init(&s, FULL);
    CHECK(!agent_app_in_front(&s));
    s.app_session = s.app_foreground = true;
    CHECK(agent_app_in_front(&s));

    AgentOrder o;
    memset(&o, 0, sizeof(o));
    o.id = 7;
    CHECK(agent_forward(&s, &o));
    o.id = 8;
    CHECK(agent_forward(&s, &o));
    AgentOrder taken;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = &taken;
    c.buf_out_cap = sizeof(taken);
    CHECK(call(&s, AgentCmd_PopOrder, &c) == 0 && taken.id == 7);

    const uint8_t away = 0;
    memset(&c, 0, sizeof(c));
    c.in = &away;
    c.in_len = 1;
    CHECK(call(&s, AgentCmd_SetForeground, &c) == 0 && !agent_app_in_front(&s));

    uint32_t back[AGENT_ORDERS_MAX];
    CHECK(agent_take_unpopped(&s, back, AGENT_ORDERS_MAX) == 1 && back[0] == 8);
    CHECK(agent_take_unpopped(&s, back, AGENT_ORDERS_MAX) == 0);
    // The one it took stays its own, to answer or to leave at its close.
    CHECK(agent_take_closed(&s, back, AGENT_ORDERS_MAX) == 0 && agent_session_closed(&s) == 1);
}

// PlayGuard says it can ask about an order for the group, for its session only.
static void test_confirms_group(void)
{
    static AgentShared s;
    agent_shared_init(&s, FULL);
    const uint8_t yes = 1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &yes;
    c.in_len = 1;
    CHECK(call(&s, AgentCmd_ConfirmsGroup, &c) == AGENT_RC_NO_SESSION && !s.app_confirms_group);
    s.app_session = s.app_foreground = true;
    CHECK(call(&s, AgentCmd_ConfirmsGroup, &c) == 0 && s.app_confirms_group && s.foreground_changed);   // what waited comes again
    s.foreground_changed = false;
    CHECK(call(&s, AgentCmd_ConfirmsGroup, &c) == 0 && !s.foreground_changed);
    c.in_len = 0;
    CHECK(call(&s, AgentCmd_ConfirmsGroup, &c) == AGENT_RC_BAD_INPUT);
    agent_session_closed(&s);
    CHECK(!s.app_confirms_group);
}

// The parent allowed `module` under `identity`.
static void allow(AgentRelay *r, const char *module, const char *identity, bool publish, bool orders)
{
    BlGrant *g = &r->access.grants.items[r->access.grants.count++];
    memset(g, 0, sizeof(*g));
    snprintf(g->module, sizeof(g->module), "%s", module);
    snprintf(g->programs[0], BL_IDENTITY_MAX, "%s", identity);
    g->n_programs = 1;
    g->allowed = true;
    g->publish = publish;
    g->orders = orders;
}

static void test_sealed_link(void)
{
    static AgentShared s;
    agent_shared_init(&s, "1.0.0");
    AgentCall c;
    uint32_t reads = 7;
    // No session needed; 0 until the console's key was had.
    memset(&c, 0, sizeof(c));
    c.out = &reads;
    c.out_cap = sizeof(reads);
    CHECK(call(&s, AgentCmd_SealedLink, &c) == 0 && c.out_len == sizeof(reads) && reads == 0);
    s.sealed_link = true;
    CHECK(call(&s, AgentCmd_SealedLink, &c) == 0 && reads == 1);
    c.out_cap = 2;
    CHECK(call(&s, AgentCmd_SealedLink, &c) == AGENT_RC_BAD_INPUT);
}

static void test_relay(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    agent_relay_set_version(&r, FULL);
    agent_relay_set_link(&r, "0123abcd", true);
    allow(&r, "playshelf", "unknown", true, true);

    // Info (the frozen layout) cuts it, InfoVersion has it whole, with no session.
    BlRelayInfo info;
    int slot = -1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.out = &info;
    c.out_cap = sizeof(info);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Info, &c) == 0 && c.out_len == sizeof(info));
    CHECK(info.protocol == BL_RELAY_PROTOCOL && !strcmp(info.version, CUT));
    char out[BL_RELAY_VERSION_MAX + 8];
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_InfoVersion, &c) == 0 && !strcmp(out, FULL) && c.buf_out_len == sizeof(FULL));
    c.buf_out_cap = 4;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_InfoVersion, &c) == AGENT_RC_BAD_INPUT);

    // Hello cuts the homebrew's, SetVersion gives the whole.
    BlRelayHello h;
    BlRelayHelloReply rep;
    memset(&h, 0, sizeof(h));
    h.protocol = BL_RELAY_PROTOCOL;
    snprintf(h.module, sizeof(h.module), "playshelf");
    memcpy(h.version, FULL, sizeof(h.version) - 1);
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    c.out = &rep;
    c.out_cap = sizeof(rep);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Hello, &c) == 0 && rep.accepted && slot >= 0);
    char module[BL_APP_MODULE_MAX], version[BL_RELAY_VERSION_MAX];
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, CUT));
    memset(&c, 0, sizeof(c));
    c.buf = FULL;
    c.buf_len = sizeof(FULL) - 1;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == 0);
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, FULL));
    c.buf_len = 0;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == AGENT_RC_BAD_INPUT);
    char big[BL_RELAY_VERSION_MAX];
    memset(big, '7', sizeof(big));
    c.buf = big;
    c.buf_len = sizeof(big);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_SetVersion, &c) == AGENT_RC_TOO_LARGE);
    CHECK(agent_relay_module_at(&r, slot, module, sizeof(module), version, sizeof(version)) && !strcmp(version, FULL));

    // No session, no SetVersion.
    int none = -1;
    c.buf = FULL;
    c.buf_len = sizeof(FULL) - 1;
    CHECK(agent_relay_dispatch(&r, &none, BlRelayCmd_SetVersion, &c) == AGENT_RC_NO_SESSION);
    // A command neither knows is still "unknown": the answer an older peer gives these two.
    CHECK(agent_relay_dispatch(&r, &slot, 99, &c) == AGENT_RC_UNKNOWN_CMD);
    static AgentShared s;
    agent_shared_init(&s, FULL);
    CHECK(agent_dispatch(&s, 99, &c) == AGENT_RC_NO_SESSION || agent_dispatch(&s, 99, &c) == AGENT_RC_UNKNOWN_CMD);
}

static uint32_t relay_publish(AgentRelay *r, int *slot, const char *sub, const char *payload);

static BlRelayOpenReply open_app(AgentRelay *r, int *slot, const char *module, uint16_t min, uint16_t max)
{
    BlRelayOpen in;
    memset(&in, 0, sizeof(in));
    in.size = sizeof(in);
    in.min_protocol = min;
    in.max_protocol = max;
    in.features = BL_RELAY_FEATURE_ORDERS;
    snprintf(in.module, sizeof(in.module), "%s", module);
    snprintf(in.version, sizeof(in.version), "%s", FULL);
    snprintf(in.name, sizeof(in.name), "Ask for Time");
    BlRelayOpenReply rep;
    memset(&rep, 0xAA, sizeof(rep));
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = &in;
    c.buf_len = sizeof(in);
    c.buf_out = &rep;
    c.buf_out_cap = sizeof(rep);
    CHECK(agent_relay_dispatch(r, slot, BlRelayCmd_Open, &c) == 0 && c.buf_out_len == sizeof(rep));
    return rep;
}

static void test_open(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    agent_relay_set_link(&r, "0123abcd", true);
    int a = -1, b = -1, none = -1;
    static const char *const ALLOWED[] = {"asktime", "other", "second", "third"};
    for (int i = 0; i < 4; i++) allow(&r, ALLOWED[i], "unknown", true, true);
    BlRelayOpenReply rep = open_app(&r, &a, "asktime", 1, 3);
    CHECK(rep.reason == BlRelayReason_Ok && rep.protocol == 1 && a >= 0 && rep.size == sizeof(rep));
    CHECK(rep.features == (BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED) && !strcmp(rep.console_id, "0123abcd"));
    CHECK(rep.payload_max == BL_RELAY_PAYLOAD_MAX && rep.order_max == BL_RELAY_ORDER_MAX && rep.publish_per_s == 10);
    char module[BL_APP_MODULE_MAX], version[AGENT_VERSION_MAX];
    CHECK(agent_relay_module_at(&r, a, module, sizeof(module), version, sizeof(version)) && !strcmp(version, FULL));

    CHECK(open_app(&r, &none, "asktime", 1, 1).reason == BlRelayReason_AlreadyOpen);
    CHECK(open_app(&r, &a, "other", 1, 1).reason == BlRelayReason_AlreadyOpen);   // the session has its module
    CHECK(open_app(&r, &none, "lantern", 1, 1).reason == BlRelayReason_NameReserved);
    CHECK(open_app(&r, &none, "playguard", 1, 1).reason == BlRelayReason_NameReserved);
    CHECK(open_app(&r, &none, "Ask", 1, 1).reason == BlRelayReason_NameInvalid);
    CHECK(open_app(&r, &none, "newer", 2, 3).reason == BlRelayReason_AgentTooOld);
    CHECK(open_app(&r, &none, "older", 0, 0).reason == BlRelayReason_AppTooOld);
    CHECK(open_app(&r, &b, "second", 1, 1).reason == BlRelayReason_Ok);
    CHECK(open_app(&r, &none, "third", 1, 1).reason == BlRelayReason_NoRoom && none == -1);

    // A request cut before the module's end, and no buffer to answer in.
    uint8_t cut[12] = { sizeof(cut) };
    uint8_t out[BL_RELAY_SIZE_OPEN_REPLY];
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = cut;
    c.buf_len = sizeof(cut);
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    CHECK(agent_relay_dispatch(&r, &none, BlRelayCmd_Open, &c) == AGENT_RC_BAD_INPUT);
    c.buf_out = NULL;
    CHECK(agent_relay_dispatch(&r, &none, BlRelayCmd_Open, &c) == AGENT_RC_BAD_INPUT);
}

// Ten publications a second for a module: the others wait, the newest of a topic.
static void test_rate(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    int a = -1, b = -1;
    allow(&r, "asktime", "unknown", true, true);
    allow(&r, "other", "unknown", true, true);
    CHECK(open_app(&r, &a, "asktime", 1, 1).reason == BlRelayReason_Ok);
    char topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
    static char out[BL_RELAY_PAYLOAD_MAX];
    size_t n = 0;
    bool retained = false;
    uint64_t t = 5000;
    for (int i = 0; i < BL_RELAY_PUBLISH_PER_S; i++) {
        CHECK(relay_publish(&r, &a, "state", "x") == 0);
        CHECK(agent_relay_take_publish(&r, t, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    }
    CHECK(relay_publish(&r, &a, "state", "late") == 0);
    CHECK(!agent_relay_take_publish(&r, t, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    // Another module is not held back by it.
    CHECK(open_app(&r, &b, "other", 1, 1).reason == BlRelayReason_Ok);
    CHECK(relay_publish(&r, &b, "state", "y") == 0);
    CHECK(agent_relay_take_publish(&r, t, topic, sizeof(topic), out, sizeof(out), &n, &retained) && !strcmp(topic, "other/state"));
    // Closing and opening again gives nothing back.
    agent_relay_closed(&r, a, 0);
    a = -1;
    CHECK(open_app(&r, &a, "asktime", 1, 1).reason == BlRelayReason_Ok && relay_publish(&r, &a, "state", "late") == 0);
    CHECK(!agent_relay_take_publish(&r, t + 99, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    CHECK(agent_relay_take_publish(&r, t + 100, topic, sizeof(topic), out, sizeof(out), &n, &retained) && n == 4);
}

// A manager that asked the agent to leave and never came back (it crashed, the
// console slept): the agent returns by itself, the rules with it.
static void test_leaving_ends(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    int slot = -1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    CHECK(!agent_relay_leaving(&r, 1000));
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Shutdown, &c) == 0);
    CHECK(agent_relay_leaving(&r, 1000) && agent_relay_leaving(&r, 1000 + BL_RELAY_LEAVE_MS - 1));
    CHECK(!agent_relay_leaving(&r, 1000 + BL_RELAY_LEAVE_MS) && !agent_relay_leaving(&r, 1001 + BL_RELAY_LEAVE_MS));
    // Asked again: the whole time again; Resume ends it at once.
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Shutdown, &c) == 0 && agent_relay_leaving(&r, 500000));
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Shutdown, &c) == 0 && agent_relay_leaving(&r, 600000));
    CHECK(agent_relay_leaving(&r, 500000 + BL_RELAY_LEAVE_MS));
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Resume, &c) == 0 && !agent_relay_leaving(&r, 600001));
}

// Whose records are the last, with the clock right or set back.
static void test_whose_records(void)
{
    static SyncRecordsFile f;
    static AgentNroState nro;
    SyncRecords r;
    char out[768];
    static const char NRO[] = "extra_weekday=-1\nread_only=0\nfirmware=23.0.1\nsave=7\n";
    agent_nro_parse(&nro, NRO, sizeof(NRO) - 1);
    CHECK(nro.known && nro.save == 7);
    // The agent read that one, then changed the records: its own, whatever the time.
    sync_records_file_parse(&f, &r, "later=x\n", 8);
    CHECK(f.nro_save == 0);
    f.nro_save = nro.save;
    const size_t n = sync_records_file_write(&f, &r, out, sizeof(out));
    CHECK(n && strstr(out, "nro_save=7\n") && strstr(out, "later=x\n"));
    sync_records_file_parse(&f, &r, out, n);
    CHECK(f.nro_save == 7 && sync_records_file_write(&f, &r, out, sizeof(out)) == n);
    CHECK(sync_records_agent_newer(nro.save, f.nro_save, false) && sync_records_agent_newer(nro.save, f.nro_save, true));
    // PlayGuard saved since.
    CHECK(!sync_records_agent_newer(8, f.nro_save, true));
    // A file without the number: the times, as before.
    CHECK(sync_records_agent_newer(0, 7, true) && !sync_records_agent_newer(7, 0, false));
}

// agent_state.txt: its schema, a newer one left as it is, unknown keys kept.
static void test_records_file(void)
{
    static SyncRecordsFile f;
    SyncRecords r;
    char out[768];
    static const char OLD[] = "extra_weekday=4\nextra_date=2026-10-08\nextra_base=90\nextra_value=120\nlater=a b\n";
    sync_records_file_parse(&f, &r, OLD, sizeof(OLD) - 1);
    CHECK(r.extra_weekday == 4 && r.extra_value == 120);
    size_t n = sync_records_file_write(&f, &r, out, sizeof(out));
    CHECK(n && !strncmp(out, "schema=1\n", 9) && strstr(out, "extra_value=120\n") && strstr(out, "later=a b\n"));
    static const char NEWER[] = "schema=2\nextra_weekday=4\nextra_date=2026-10-08\nread_only=0\nfirmware=23.0.1\n";
    sync_records_file_parse(&f, &r, NEWER, sizeof(NEWER) - 1);
    CHECK(r.extra_weekday == -1 && sync_records_file_write(&f, &r, out, sizeof(out)) == 0);
    // PlayGuard's nro_state.txt, newer: nothing is allowed.
    static AgentNroState nro;
    agent_nro_parse(&nro, NEWER, sizeof(NEWER) - 1);
    CHECK(!nro.known && !agent_may_write(&nro, "23.0.1") && nro.records.extra_weekday == -1);
    sync_records_file_parse(&f, &r, "", 0);
    CHECK(r.extra_weekday == -1 && sync_records_file_write(&f, &r, out, sizeof(out)) > 0);
}

static uint32_t relay_publish(AgentRelay *r, int *slot, const char *sub, const char *payload)
{
    char b[128];
    b[0] = 1;   // retained
    const size_t n = strlen(sub);
    memcpy(b + 1, sub, n + 1);
    memcpy(b + 2 + n, payload, strlen(payload));
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = b;
    c.buf_len = 2 + n + strlen(payload);
    return agent_relay_dispatch(r, slot, BlRelayCmd_Publish, &c);
}

// The connection lost on a publication: it goes out after, unless a newer one
// waits on its topic.
static void test_unsent(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    allow(&r, "pulka", "unknown", true, true);
    static const BlRelayHello HELLO = { BL_RELAY_PROTOCOL, "pulka", "1.0.0", { 0 } };
    BlRelayHelloReply rep;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &HELLO;
    c.in_len = sizeof(HELLO);
    c.out = &rep;
    c.out_cap = sizeof(rep);
    int slot = -1;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_Hello, &c) == 0 && slot >= 0);
    char topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
    static char out[BL_RELAY_PAYLOAD_MAX];
    size_t n = 0;
    bool retained = false;
    CHECK(relay_publish(&r, &slot, "state", "one") == 0);
    CHECK(agent_relay_take_publish(&r, 1000, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    CHECK(agent_relay_put_back(&r, topic, out, n, retained));
    n = 0;
    CHECK(agent_relay_take_publish(&r, 1000, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    CHECK(!strcmp(topic, "pulka/state") && n == 3 && !memcmp(out, "one", 3) && retained);
    CHECK(relay_publish(&r, &slot, "state", "two") == 0);
    CHECK(!agent_relay_put_back(&r, topic, out, n, retained));
    CHECK(agent_relay_take_publish(&r, 1000, topic, sizeof(topic), out, sizeof(out), &n, &retained) && !memcmp(out, "two", 3));
    CHECK(!agent_relay_take_publish(&r, 1000, topic, sizeof(topic), out, sizeof(out), &n, &retained));
    agent_relay_closed(&r, slot, 0);
    CHECK(!agent_relay_put_back(&r, "pulka/state", "x", 1, true));

    // PlayGuard's documents.
    static AgentShared s;
    agent_shared_init(&s, "test");
    memcpy(s.names, "{}", 3);
    s.names_info.len = 2;
    s.names_info.fresh = true;
    CHECK(agent_take_doc(s.names, &s.names_info, out, sizeof(out)) == 2);
    CHECK(agent_take_doc(s.names, &s.names_info, out, sizeof(out)) == 0);
    agent_doc_unsent(&s.names_info);
    CHECK(agent_take_doc(s.names, &s.names_info, out, sizeof(out)) == 2);
}

// A waiting backup: held by its app, or the agent's, never both.
static void test_holds(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    int slot = -1;
    uint32_t busy = 9;
    static const char GUARD[] = "dev.boreale.playguard";
    AgentCall c = { .buf = GUARD, .buf_len = sizeof(GUARD), .out = &busy, .out_cap = sizeof(busy), .session = 7 };
    // An agent that sends none: an app takes the command as unknown.
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == AGENT_RC_UNKNOWN_CMD);
    r.backups = true;
    CHECK(agent_relay_send_begin(&r, GUARD) && !agent_relay_held(&r, GUARD));
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == 0 && c.out_len == 4 && busy == 1);
    CHECK(agent_relay_held(&r, GUARD));
    agent_relay_send_end(&r);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == 0 && busy == 0);   // again: the same hold
    CHECK(!agent_relay_send_begin(&r, GUARD) && agent_relay_send_begin(&r, "org.example.shelf"));
    agent_relay_send_end(&r);
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxRelease, &c) == 0 && !agent_relay_held(&r, GUARD));
    // The session's end lets go, another session's release does not.
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == 0);
    c.session = 8;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxRelease, &c) == 0 && agent_relay_held(&r, GUARD));
    agent_relay_unhold(&r, 7);
    CHECK(!agent_relay_held(&r, GUARD));
    // No room, no id.
    for (uint32_t i = 1; i <= AGENT_RELAY_HOLDS; i++) {
        c.session = i;
        CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == 0);
    }
    c.session = 99;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == AGENT_RC_FULL);
    c.buf_len = 0;
    CHECK(agent_relay_dispatch(&r, &slot, BlRelayCmd_OutboxHold, &c) == AGENT_RC_BAD_INPUT);
}

static void test_utc_offset(void)
{
    // 2026-12-21 23:06:06 UTC is 2026-12-22 00:06:06 in Paris: one hour, not minus 23.
    const int64_t day = 20808;   // 2026-12-21
    const uint64_t t = (uint64_t)day * 86400 + 23 * 3600 + 6 * 60 + 6;
    CHECK(agent_utc_offset(day + 1, 6 * 60 + 6, t) == 3600);
    CHECK(agent_utc_offset(day, 18 * 3600 + 6 * 60 + 6, t) == -5 * 3600);       // the same day, west
    CHECK(agent_utc_offset(day + 1, 13 * 3600 + 6 * 60 + 6, t) == 14 * 3600);   // the far east
    CHECK(agent_utc_offset(day - 1, 14 * 3600, (uint64_t)day * 86400 + 3600) == -11 * 3600);   // the day before, west
}

// ---- who may relay ----

static AgentRegistry s_registry;   // what the fake card says of the module asked
static BlRelayOpenReply s_reply;

static AgentRegistry fake_registry(void *ctx, const char *module)
{
    (void)ctx;
    (void)module;
    return s_registry;
}

static int64_t fake_time(void *ctx) { (void)ctx; return 1000; }

static const AgentRelayHost FAKE_HOST = {NULL, fake_registry, fake_time};

// Open as the program `identity` (NULL: not said), from the IPC session `session`.
static uint16_t open_as(AgentRelay *r, int *slot, const char *module, const char *identity, uint32_t session)
{
    BlRelayOpen in;
    memset(&in, 0, sizeof(in));
    in.size = sizeof(in);
    in.min_protocol = in.max_protocol = 1;
    snprintf(in.module, sizeof(in.module), "%s", module);
    snprintf(in.version, sizeof(in.version), "1.0.0");
    snprintf(in.name, sizeof(in.name), "Ask \"for\" Time");
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = &in;
    c.buf_len = sizeof(in);
    c.buf_out = &s_reply;
    c.buf_out_cap = sizeof(s_reply);
    c.identity = identity;
    c.program_id = identity ? 0x010000000000100DULL : 0;
    c.session = session;
    CHECK(agent_relay_dispatch(r, slot, BlRelayCmd_Open, &c) == 0);
    return s_reply.reason;
}

static uint32_t call_as(AgentRelay *r, int *slot, uint32_t cmd, uint32_t session, const char *sub, bool retained)
{
    char b[160];
    b[0] = retained ? 1 : 0;
    const size_t n = strlen(sub);
    memcpy(b + 1, sub, n + 1);
    b[2 + n] = 'x';
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = b;
    c.buf_len = 3 + n;
    c.session = session;
    return agent_relay_dispatch(r, slot, cmd, &c);
}

static void test_access(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    r.host = &FAKE_HOST;
    s_registry = AgentRegistry_Absent;
    int a = -1;

    // No decision: refused, and one request noted however often it asks.
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Pending && a == -1);
    CHECK(r.access.requests.count == 1 && r.access.requests_dirty);
    r.access.requests_dirty = false;
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Pending && !r.access.requests_dirty);
    static char text[BL_GRANTS_TEXT];
    static BlJTok toks[BL_GRANTS_TOKENS];
    size_t n = bl_requests_write(&r.access.requests, text, sizeof(text));
    static BlRequests back;
    CHECK(n && bl_requests_parse(&back, text, n, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Ok && back.count == 1);
    CHECK(!strcmp(back.items[0].module, "asktime") && !strcmp(back.items[0].name, "Ask \"for\" Time"));
    CHECK(!strcmp(back.items[0].identity, "hbl") && !strcmp(back.items[0].program_id, "010000000000100D"));
    CHECK(back.items[0].first == 1000 && back.items[0].last == 1000);

    // Allowed under the loader: admitted; another program under that name is not,
    // nor one that says nothing (Hello); both ask.
    allow(&r, "asktime", "hbl", true, false);
    CHECK(open_as(&r, &a, "asktime", "4200000000000001", 2) == BlRelayReason_OtherProgram);
    CHECK(open_as(&r, &a, "asktime", NULL, 2) == BlRelayReason_OtherProgram);
    CHECK(r.access.requests.count == 3);
    agent_relay_apply(&r);
    CHECK(r.access.requests.count == 2);   // the allowed one is answered
    CHECK(open_as(&r, &a, "asktime", "hbl", 3) == BlRelayReason_Ok && a >= 0);
    // Publish only: said in the reply, and no order reaches it.
    CHECK(!(s_reply.features & BL_RELAY_FEATURE_ORDERS) && (s_reply.features & BL_RELAY_FEATURE_PUBLISH));
    CHECK(!agent_relay_deliver(&r, "asktime/ask/set", "1", 1, false));
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 3, "state", true) == 0);
    // Another author's app does not stop the agent.
    CHECK(call_as(&r, &a, BlRelayCmd_Shutdown, 3, "x", false) == AGENT_RC_DENIED && !agent_relay_leaving(&r, 1));

    // Past its room of retained documents, a new one is refused.
    char sub[16];
    for (int i = 1; i < AGENT_TOPICS_PER_MODULE; i++) {
        snprintf(sub, sizeof(sub), "t%d", i);
        CHECK(agent_access_remember(&r.access, "asktime", sub));
    }
    r.sessions[a].out[0].used = false;
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 3, "one-more", true) == AGENT_RC_FULL);
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 3, "one-more", false) == 0);

    // The topics survive a restart.
    static char topics[AGENT_TOPICS_TEXT];
    n = agent_access_topics_write(&r.access, topics, sizeof(topics));
    agent_access_topics_parse(&r.access, topics, n);
    char module[BL_APP_MODULE_MAX], got[BL_RELAY_SUB_MAX];
    size_t at = 0;
    CHECK(!agent_access_to_clear(&r.access, &at, module, sizeof(module), got, sizeof(got)));   // still allowed

    // Revoked: the session ends, its documents are to clear, and its place can be
    // taken by another without the old session ending or using it.
    r.access.grants.items[0].allowed = false;
    const int old = a;
    agent_relay_apply(&r);
    CHECK(!agent_relay_is_open(&r, "asktime"));
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 3, "state", true) == AGENT_RC_NO_SESSION);
    int b = -1, cleared = 0;
    allow(&r, "newcomer", "hbl", true, true);
    CHECK(open_as(&r, &b, "newcomer", "hbl", 4) == BlRelayReason_Ok && b == old);
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 3, "state", true) == AGENT_RC_NO_SESSION);
    agent_relay_closed(&r, a, 3);
    CHECK(agent_relay_is_open(&r, "newcomer"));
    while (agent_access_to_clear(&r.access, &at, module, sizeof(module), got, sizeof(got))) {
        CHECK(!strcmp(module, "asktime"));
        agent_access_cleared(&r.access, module, got);
        cleared++;
    }
    CHECK(cleared == AGENT_TOPICS_PER_MODULE + 1 && r.access.requests.count == 0);   // and the order topic it was sent on
    int x = -1;
    CHECK(open_as(&r, &x, "asktime", "hbl", 5) == BlRelayReason_Revoked && r.access.requests.count == 0);
}

// Boréale's own app is admitted by its registry, under its name alone.
static void test_access_ours(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    r.host = &FAKE_HOST;
    int a = -1;
    s_registry = AgentRegistry_On;
    CHECK(open_as(&r, &a, "pulka", NULL, 1) == BlRelayReason_Ok);
    CHECK(call_as(&r, &a, BlRelayCmd_Shutdown, 1, "x", false) == 0);
    // A registry that did not read once does not end it; its switch off does.
    s_registry = AgentRegistry_Absent;
    agent_relay_apply(&r);
    CHECK(agent_relay_is_open(&r, "pulka"));
    s_registry = AgentRegistry_Off;
    agent_relay_apply(&r);
    CHECK(!agent_relay_is_open(&r, "pulka"));
    a = -1;
    CHECK(open_as(&r, &a, "pulka", "hbl", 2) == BlRelayReason_Off);
    CHECK(open_as(&r, &a, "asktime", "hbl", 2) == BlRelayReason_Off);
    // Not installed: it asks like any other; refused by the parent: refused.
    s_registry = AgentRegistry_Absent;
    CHECK(open_as(&r, &a, "pulka", "hbl", 2) == BlRelayReason_Pending);
    s_registry = AgentRegistry_On;
    allow(&r, "pulka", "hbl", true, true);
    r.access.grants.items[0].allowed = false;
    CHECK(open_as(&r, &a, "pulka", "hbl", 2) == BlRelayReason_Revoked);
    // A registry does not open the way for another's name.
    CHECK(open_as(&r, &a, "asktime", "hbl", 2) == BlRelayReason_Pending);
}

static void test_grants_file(void)
{
    static BlGrants g;
    static BlJTok toks[BL_GRANTS_TOKENS];
    static const char TEXT[] =
        "{\"schema\":1,\"later\":[1],\"apps\":{"
        "\"asktime\":{\"name\":\"Ask\",\"allowed\":true,\"publish\":true,\"programs\":[\"hbl\",\"unknown\"],\"new\":{}},"
        "\"gone\":{\"allowed\":false},\"undecided\":{\"publish\":true},\"Bad Name\":{\"allowed\":true}}}";
    CHECK(bl_grants_parse(&g, TEXT, sizeof(TEXT) - 1, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Ok && g.count == 2);
    const BlGrant *a = bl_grants_find(&g, "asktime");
    CHECK(a && a->allowed && a->publish && !a->orders && bl_grant_has_program(a, "unknown") && !bl_grant_has_program(a, "x"));
    CHECK(bl_grants_find(&g, "gone") && !bl_grants_find(&g, "undecided"));
    static const char NEWER[] = "{\"schema\":2,\"apps\":{\"asktime\":{\"allowed\":true}}}";
    CHECK(bl_grants_parse(&g, NEWER, sizeof(NEWER) - 1, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Newer && !g.count);
    CHECK(bl_grants_parse(&g, TEXT, 40, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Bad && !g.count);

    // What a later agent added to a request is written back.
    static BlRequests q;
    static char out[BL_GRANTS_TEXT];
    static const char ASK[] = "{\"schema\":1,\"requests\":[{\"module\":\"asktime\",\"identity\":\"hbl\",\"why\":\"x\"}]}";
    CHECK(bl_requests_parse(&q, ASK, sizeof(ASK) - 1, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Ok && q.count == 1);
    CHECK(bl_requests_write(&q, out, sizeof(out)) && strstr(out, "\"why\":\"x\""));
    // A ninth makes the one asked longest ago leave.
    for (int i = 0; i < BL_REQUESTS_MAX; i++) {
        BlRequest ask;
        memset(&ask, 0, sizeof(ask));
        snprintf(ask.module, sizeof(ask.module), "app%d", i);
        snprintf(ask.identity, sizeof(ask.identity), "hbl");
        CHECK(bl_requests_note(&q, &ask, 100 + i));
    }
    CHECK(q.count == BL_REQUESTS_MAX && strcmp(q.items[0].module, "asktime"));

    // The name a Hello or an Open asks for, read before the request.
    BlRelayHello h = {BL_RELAY_PROTOCOL, "asktime", "1", {0}};
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &h;
    c.in_len = sizeof(h);
    char module[BL_APP_MODULE_MAX];
    CHECK(agent_relay_asks(BlRelayCmd_Hello, &c, module) && !strcmp(module, "asktime"));
    CHECK(!agent_relay_asks(BlRelayCmd_Publish, &c, module));
    snprintf(h.module, sizeof(h.module), "../x");
    CHECK(!agent_relay_asks(BlRelayCmd_Hello, &c, module));

    static AgentAccess acc;
    agent_access_topics_parse(&acc, "schema=2\ntopic=asktime/state\n", 30);
    CHECK(acc.topics_newer && !acc.topics[0].module[0]);
}

static bool line_is(AgentRelay *r, uint64_t now_ms, const char *want)
{
    char line[AGENT_RELAY_LINE_MAX] = "";
    if (!agent_relay_take_line(r, now_ms, line)) return false;
    if (strcmp(line, want)) printf("line: %s\n", line);
    return !strcmp(line, want);
}

// What an app did is dated, and said in the journal under its name.
static void test_activity(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    r.host = &FAKE_HOST;   // its clock says 1000
    s_registry = AgentRegistry_Absent;
    char line[AGENT_RELAY_LINE_MAX];
    int a = -1;

    // Waiting for a decision: said, but any name can ask, so not put on record.
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Pending);
    CHECK(line_is(&r, 5000, "app=asktime refused: pending"));
    CHECK(!r.access.activity.count && !r.access.activity_dirty);
    // Asked again within the minute: nothing new to say.
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Pending);
    CHECK(!agent_relay_take_line(&r, 6000, line));
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Pending);
    CHECK(line_is(&r, 65000, "app=asktime refused: pending (after 1 repeat(s))"));
    // A name that is none is not repeated.
    CHECK(open_as(&r, &a, "x\ny", "hbl", 1) == BlRelayReason_NameInvalid);
    CHECK(line_is(&r, 65000, "an app refused: name-invalid"));

    allow(&r, "asktime", "hbl", true, true);
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Ok);
    CHECK(line_is(&r, 70000, "app=asktime opened: version 1.0.0, identity hbl, protocol 1"));
    const BlActivity *q = bl_activities_find(&r.access.activity, "asktime");
    CHECK(q && q->has_last && q->last == 1000 && !q->has_refused && r.access.activity_dirty);

    static char text[BL_GRANTS_TEXT];
    size_t n = bl_activities_write(&r.access.activity, text, sizeof(text));
    CHECK(n && strstr(text, "\"apps\":[{\"module\":\"asktime\",\"last\":1000}]"));
    bl_activities_saved(&r.access.activity);
    r.access.activity_dirty = false;
    // What it does next does not write the card within the hour.
    CHECK(call_as(&r, &a, BlRelayCmd_Publish, 1, "state", true) == 0 && !r.access.activity_dirty);
    CHECK(call_as(&r, &a, BlRelayCmd_Close, 1, "x", false) == 0 && !r.access.activity_dirty);
    CHECK(line_is(&r, 71000, "app=asktime publish state, retained, 1 B, waits: offline: (text not shown)"));
    CHECK(line_is(&r, 71000, "app=asktime closed: 1 published, 0 order(s), 1 not sent, 0 order(s) not taken"));

    // Revoked: the refusal is on record, beside what it did before.
    r.access.grants.items[0].allowed = false;
    a = -1;
    CHECK(open_as(&r, &a, "asktime", "hbl", 2) == BlRelayReason_Revoked && r.access.activity_dirty);
    CHECK(line_is(&r, 72000, "app=asktime refused: revoked"));
    n = bl_activities_write(&r.access.activity, text, sizeof(text));
    CHECK(n && strstr(text, "\"last\":1000,\"refused\":1000"));
    CHECK(!strstr(text, "Ask"));   // nothing the app says of itself

    // Ended by the agent.
    r.access.grants.items[0].allowed = true;
    a = -1;
    CHECK(open_as(&r, &a, "asktime", "hbl", 3) == BlRelayReason_Ok);
    CHECK(agent_relay_take_line(&r, 140000, line));
    r.access.grants.items[0].allowed = false;
    agent_relay_apply(&r);
    CHECK(line_is(&r, 141000, "app=asktime ended: revoked, 0 published, 0 order(s)"));

    // However many names ask, a minute holds no more than its lines.
    int said = 0;
    for (int i = 0; i < 2 * AGENT_RELAY_LINES_PER_MIN; i++) {
        char module[BL_APP_MODULE_MAX];
        snprintf(module, sizeof(module), "flood%d", i);
        int f = -1;
        open_as(&r, &f, module, "hbl", 9);
        while (agent_relay_take_line(&r, 300000, line)) said++;
    }
    CHECK(said == AGENT_RELAY_LINES_PER_MIN);
}

static uint32_t publish_text(AgentRelay *r, int *slot, const char *sub, const void *payload, size_t len)
{
    static uint8_t b[BL_RELAY_PAYLOAD_MAX + BL_RELAY_SUB_MAX + 2];
    const size_t n = bl_relay_encode_publish(sub, payload, len, false, b, sizeof(b));
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf = b;
    c.buf_len = n;
    c.session = 1;
    return agent_relay_dispatch(r, slot, BlRelayCmd_Publish, &c);
}

// Every exchange is said, with its content unless it must not be.
static void test_traffic_lines(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    agent_relay_set_link(&r, "0123abcd", true);
    agent_relay_set_secret(&r, "hunter2!");
    r.host = &FAKE_HOST;
    s_registry = AgentRegistry_Absent;
    allow(&r, "asktime", "hbl", true, true);
    char line[AGENT_RELAY_LINE_MAX];
    int a = -1;
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Ok);
    CHECK(agent_relay_take_line(&r, 1000, line));
#define SAY(sub, text) CHECK(publish_text(&r, &a, sub, text, strlen(text)) == 0); r.sessions[a].out[0].used = false
    SAY("state", "{\"asking\":true,\n\"minutes\":15}");
    CHECK(line_is(&r, 2000, "app=asktime publish state, 29 B: {\"asking\":true, \"minutes\":15}"));
    // The same again within the minute is counted; a change is said.
    SAY("state", "{\"asking\":true,\n\"minutes\":15}");
    CHECK(!agent_relay_take_line(&r, 3000, line));
    SAY("state", "{\"asking\":false}");
    CHECK(line_is(&r, 4000, "app=asktime publish state, 16 B: {\"asking\":false} (after 1 repeat(s))"));
    SAY("state", "");
    CHECK(line_is(&r, 4000, "app=asktime publish state, 0 B: (empty)"));
    SAY("a", "{\"api_Token\":\"abc\"}");
    CHECK(line_is(&r, 4000, "app=asktime publish a, 19 B: (hidden: names a secret)"));
    SAY("b", "{\"x\":\"hunter2!\"}");
    CHECK(line_is(&r, 4000, "app=asktime publish b, 16 B: (hidden: holds the broker password)"));
    SAY("c", "password=abc");
    CHECK(line_is(&r, 4000, "app=asktime publish c, 12 B: (text not shown)"));
    SAY("token", "abc");
    CHECK(line_is(&r, 4000, "app=asktime publish token, 3 B: (hidden: names a secret)"));
    SAY("d", "a\x01z");
    CHECK(line_is(&r, 4000, "app=asktime publish d, 3 B: (not text)"));
    // No string is written, whatever its member is called.
    SAY("e", "{\"msg\":\"the key\",\"vapid_private\":\"zz-not-a-real-one\",\"on\":true}");
    CHECK(line_is(&r, 4000, "app=asktime publish e, 63 B: {\"msg\":\"\xE2\x80\xA6\",\"vapid_private\":\"\xE2\x80\xA6\",\"on\":true}"));
    // Nor what a list of numbers or a long number may spell, nor an odd name.
    SAY("g", "{\"b\":[12,250],\"n\":123456789012345}");
    CHECK(!agent_relay_take_line(&r, 4000, line) || (strstr(line, "(text not shown)") && !strstr(line, "123456")));
    SAY("h", "{\"b\":[12,250],\"a name far too long to be a field\":null}");
    CHECK(line_is(&r, 4000, "app=asktime publish h, 55 B: {\"b\":[\xE2\x80\xA6,\xE2\x80\xA6],\"?\":null}"));
    // Text that is not JSON: a number, a time or an order's word, else nothing.
    SAY("i", "hunter3");
    CHECK(line_is(&r, 4000, "app=asktime publish i, 7 B: (text not shown)"));
    SAY("j", "21:30");
    CHECK(line_is(&r, 4000, "app=asktime publish j, 5 B: 21:30"));
    SAY("k", "{\"a\":zzsecretzz}");
    CHECK(line_is(&r, 4000, "app=asktime publish k, 16 B: (text not shown)"));
    SAY("l", "{\"a\":\"cut short");
    CHECK(line_is(&r, 4000, "app=asktime publish l, 15 B: {\"a\":\"\xE2\x80\xA6\""));
    static char big[601];
    big[0] = '{';
    for (int i = 0; i < 60; i++) memcpy(big + 1 + 7 * i, "\"a\":12,", 7);
    SAY("big", big);
    CHECK(agent_relay_take_line(&r, 4000, line) && strlen(line) < AGENT_RELAY_LINE_MAX);
    CHECK(strlen(line) > AGENT_RELAY_LINE_MAX - 4 && !strcmp(line + strlen(line) - 3, "..."));
    {
        static const char BAD[] = "\0../x\0" "1";
        AgentCall raw;
        memset(&raw, 0, sizeof(raw));
        raw.buf = BAD;
        raw.buf_len = sizeof(BAD) - 1;
        raw.session = 1;
        CHECK(agent_relay_dispatch(&r, &a, BlRelayCmd_Publish, &raw) == AGENT_RC_BAD_INPUT);
    }
    CHECK(line_is(&r, 4000, "app=asktime publish refused: bad-topic"));

    // Orders: what came, what became of it, and the app taking it.
    CHECK(agent_relay_deliver(&r, "asktime/pause/set", "{\"minutes\":5}", 13, false));
    CHECK(line_is(&r, 5000, "app=asktime order pause/set received, waiting for the app, 13 B: {\"minutes\":5}"));
    static uint8_t out[1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX];
    uint32_t n = 0;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    c.out = &n;
    c.out_cap = sizeof(n);
    c.session = 1;
    CHECK(agent_relay_dispatch(&r, &a, BlRelayCmd_PopOrder, &c) == 0 && n);
    CHECK(line_is(&r, 5000, "app=asktime order pause/set taken by the app"));
    CHECK(agent_relay_dispatch(&r, &a, BlRelayCmd_PopOrder, &c) == 0 && !n);
    CHECK(!agent_relay_take_line(&r, 5000, line));
    CHECK(!agent_relay_deliver(&r, "other/pause/set", "1", 1, false));
    CHECK(line_is(&r, 5000, "app=other order pause/set dropped: app not open, 1 B: 1"));

    // The parent takes a right back.
    r.access.grants.items[0].orders = false;
    agent_relay_apply(&r);
    CHECK(line_is(&r, 6000, "app=asktime rights changed: publish yes, orders no, 0 not sent and 0 order(s) dropped"));
    CHECK(!agent_relay_deliver(&r, "asktime/pause/set", "1", 1, false));
    CHECK(line_is(&r, 6000, "app=asktime order pause/set dropped: no right to orders, 1 B: 1"));

    // A minute holds no more than its documents, leaves room for the rest, and
    // says what it left out.
    int said = 0;
    for (int i = 0; i < 2 * AGENT_RELAY_TRAFFIC_PER_MIN; i++) {
        char text[16];
        snprintf(text, sizeof(text), "%d", i);
        SAY("f", text);
        while (agent_relay_take_line(&r, 100000, line)) said++;
    }
    CHECK(said == AGENT_RELAY_TRAFFIC_PER_MIN);
    agent_relay_closed(&r, a, 1);
    CHECK(agent_relay_take_line(&r, 100000, line) && strstr(line, "app=asktime closed:"));
    char want[AGENT_RELAY_LINE_MAX];
    snprintf(want, sizeof(want), "%d line(s) about apps left out: too many at once", AGENT_RELAY_TRAFFIC_PER_MIN);
    CHECK(line_is(&r, 200000, want));
#undef SAY
}

static void test_public_relay(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    agent_relay_set_link(&r, "0123abcd", true);
    r.host = &FAKE_HOST;
    allow(&r, "asktime", "unknown", true, true);
    int a = -1;
    open_app(&r, &a, "asktime", BL_RELAY_PROTOCOL, BL_RELAY_PROTOCOL);
    REQUIRE(a >= 0);
    r.guarded = true;
    // An app that cannot ask is handed nothing from a public broker without TLS.
    CHECK(!agent_relay_deliver(&r, "asktime/pause/set", "1", 1, false));
    r.sessions[a].features |= BL_RELAY_FEATURE_CONFIRMS;
    CHECK(agent_relay_deliver(&r, "asktime/pause/set", "{\"ts\":1000}", 11, true));
    static uint8_t out[1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX];
    uint32_t n = 0;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    c.out = &n;
    c.out_cap = sizeof(n);
    CHECK(agent_relay_dispatch(&r, &a, BlRelayCmd_PopOrder, &c) == 0 && n && out[0] == 3);
    const char *sub = NULL;
    bool retained = false;
    CHECK(bl_relay_decode_order(out, n, &sub, NULL, NULL, &retained) && retained && !strcmp(sub, "pause/set"));
}

// Takes one order; false: none waits.
static bool pop(AgentRelay *r, int *slot, uint32_t session, bool *retained)
{
    static uint8_t out[1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX];
    uint32_t n = 0;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.buf_out = out;
    c.buf_out_cap = sizeof(out);
    c.out = &n;
    c.out_cap = sizeof(n);
    c.session = session;
    if (agent_relay_dispatch(r, slot, BlRelayCmd_PopOrder, &c) != 0 || !n) return false;
    if (retained) *retained = (out[0] & 1) != 0;
    return true;
}

static bool to_empty(AgentRelay *r, const char *want)
{
    char module[BL_APP_MODULE_MAX], sub[BL_RELAY_SUB_MAX];
    size_t at = 0;
    if (!agent_relay_to_empty(r, &at, module, sizeof(module), sub, sizeof(sub))) return false;
    return !want || !strcmp(sub, want);
}

#define KEPT(sub, text, retained) agent_relay_deliver(&r, "asktime/" sub "/set", text, sizeof(text) - 1, retained)

// An order kept by the broker while the app was closed: handed once, while it
// is fresh, and never again.
static void test_kept_orders(void)
{
    static AgentRelay r;
    agent_relay_init(&r);
    r.host = &FAKE_HOST;   // the clock says 1000
    r.order_ttl_min = 1;   // a minute, and the clocks' five
    allow(&r, "asktime", "hbl", true, true);
    int a = -1;
    CHECK(open_as(&r, &a, "asktime", "hbl", 1) == BlRelayReason_Ok);
    bool retained = false;

    // Fresh: handed, said to have waited, then its topic is to be emptied.
    CHECK(KEPT("answer", "{\"ts\":990,\"minutes\":15}", true));
    CHECK(KEPT("answer", "{\"ts\":990,\"minutes\":15}", true));   // subscribed again: once in the queue
    CHECK(!to_empty(&r, NULL));
    CHECK(pop(&r, &a, 1, &retained) && retained && !pop(&r, &a, 1, NULL));
    CHECK(to_empty(&r, "answer/set"));

    // Handed again by the broker, the emptying lost: not the app's twice, even
    // after a restart.
    static char text[AGENT_TOPICS_TEXT];
    const size_t n = agent_access_topics_write(&r.access, text, sizeof(text));
    CHECK(n && !strstr(text, "minutes"));   // what it said is not on the card
    agent_access_topics_parse(&r.access, text, n);
    CHECK(to_empty(&r, "answer/set"));
    agent_access_emptied(&r.access, "asktime", "answer/set");
    CHECK(!to_empty(&r, NULL));
    CHECK(!KEPT("answer", "{\"ts\":990,\"minutes\":15}", true) && !pop(&r, &a, 1, NULL));
    CHECK(to_empty(&r, "answer/set"));
    agent_access_emptied(&r.access, "asktime", "answer/set");
    // The same words sent live are a new press; a newer stamp is a new order.
    CHECK(KEPT("answer", "{\"ts\":990,\"minutes\":15}", false) && pop(&r, &a, 1, &retained) && !retained);
    CHECK(KEPT("answer", "{\"ts\":995,\"minutes\":15}", true) && pop(&r, &a, 1, NULL));

    // Not handed, and emptied: no stamp, too old, stamped in the future.
    CHECK(!KEPT("a", "{\"minutes\":15}", true) && !KEPT("b", "15", true));
    CHECK(!KEPT("c", "{\"ts\":1,\"minutes\":15}", true));
    CHECK(!KEPT("d", "{\"ts\":9999,\"minutes\":15}", true));
    CHECK(!pop(&r, &a, 1, NULL) && to_empty(&r, NULL));
    // Live, a stamp is the app's own to read.
    CHECK(KEPT("a", "15", false) && pop(&r, &a, 1, NULL));
    // An emptied topic is not an order.
    CHECK(!agent_relay_deliver(&r, "asktime/a/set", "", 0, false) && !pop(&r, &a, 1, NULL));

    // While a newer one waits on a topic, the broker's copy stays.
    for (size_t i = 0; i < AGENT_DONE; i++) r.access.done[i].empty = false;
    CHECK(KEPT("e", "{\"ts\":990}", false) && pop(&r, &a, 1, NULL));
    CHECK(KEPT("e", "{\"ts\":991}", false));
    CHECK(!to_empty(&r, NULL));
    CHECK(pop(&r, &a, 1, NULL) && to_empty(&r, "e/set"));

    // Closed: nothing is handed, nothing is emptied.
    for (size_t i = 0; i < AGENT_DONE; i++) r.access.done[i].empty = false;
    agent_relay_closed(&r, a, 1);
    CHECK(!KEPT("f", "{\"ts\":990}", true) && !to_empty(&r, NULL));
}
#undef KEPT

static void test_confirms_orders(void)
{
    static AgentShared s;
    agent_shared_init(&s, FULL);
    const uint8_t yes = 1;
    AgentCall c;
    memset(&c, 0, sizeof(c));
    c.in = &yes;
    c.in_len = 1;
    s.app_session = s.app_foreground = true;
    CHECK(call(&s, AgentCmd_ConfirmsOrders, &c) == 0 && s.app_confirms_orders && s.foreground_changed);
    agent_session_closed(&s);
    CHECK(!s.app_confirms_orders);
}

static void test_activity_file(void)
{
    static BlActivities a;
    static BlJTok toks[BL_GRANTS_TOKENS];
    static char out[BL_GRANTS_TEXT];
    static const char TEXT[] = "{\"schema\":1,\"since\":500,\"note\":\"n\",\"apps\":["
                               "{\"module\":\"asktime\",\"last\":1000,\"why\":\"x\"},{\"module\":\"Bad Name\"},"
                               "{\"module\":\"other\",\"refused\":0}]}";
    CHECK(bl_activities_parse(&a, TEXT, sizeof(TEXT) - 1, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Ok && a.count == 2);
    CHECK(a.since == 500 && bl_activities_find(&a, "asktime")->last == 1000 && !bl_activities_find(&a, "asktime")->has_refused);
    CHECK(bl_activities_find(&a, "other")->has_refused && !bl_activities_find(&a, "other")->has_last);
    // What a later agent added is written back.
    CHECK(bl_activities_write(&a, out, sizeof(out)) && strstr(out, "\"why\":\"x\"") && strstr(out, "\"note\":\"n\""));
    CHECK(!bl_activities_note(&a, "asktime", false, 1100, 3600) && a.items[0].last == 1100);
    CHECK(bl_activities_note(&a, "asktime", false, 4600, 3600));
    CHECK(bl_activities_note(&a, "asktime", false, 10, 3600));   // the clock set back
    CHECK(!bl_activities_note(&a, "asktime", false, 0, 3600) && a.items[0].last == 10);   // no clock: what was known stays

    static const char NEWER[] = "{\"schema\":2,\"apps\":[]}";
    CHECK(bl_activities_parse(&a, NEWER, sizeof(NEWER) - 1, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Newer && !a.count);
    CHECK(bl_activities_parse(&a, TEXT, 30, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Bad && !a.count);

    // Full: the one quiet longest makes room, and the whole fits its bound.
    for (int i = 0; i <= BL_ACTIVITY_MAX; i++) {
        char module[BL_APP_MODULE_MAX];
        memset(module, 'a', sizeof(module));
        snprintf(module + sizeof(module) - 4, 4, "%02d", i);
        CHECK(bl_activities_note(&a, module, false, 1800000000 + i, 3600));
        bl_activities_note(&a, module, true, 1800000000 + i, 3600);
    }
    CHECK(a.count == BL_ACTIVITY_MAX && a.items[0].last == 1800000000 + BL_ACTIVITY_MAX);
    CHECK(bl_activities_write(&a, out, sizeof(out)) > 0);
    const size_t n = strlen(out);
    static BlActivities back;
    CHECK(bl_activities_parse(&back, out, n, toks, BL_GRANTS_TOKENS) == BlGrantsRead_Ok && back.count == BL_ACTIVITY_MAX);
}

int main(void)
{
    test_utc_offset();
    test_sizes();
    test_pg_agent();
    test_pushed_documents();
    test_background();
    test_confirms_group();
    test_confirms_orders();
    test_public_relay();
    test_kept_orders();
    test_sealed_link();
    test_relay();
    test_open();
    test_rate();
    test_leaving_ends();
    test_holds();
    test_records_file();
    test_whose_records();
    test_unsent();
    test_access();
    test_access_ours();
    test_grants_file();
    test_activity();
    test_traffic_lines();
    test_activity_file();
    return CHECK_DONE("agent: ok");
}
