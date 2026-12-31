// Host tests for the child's time request (sync_ask.c): the file and its
// schema rule, why the button cannot serve, expiry, the answer's match and
// the retained document.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include <stdio.h>
#include <string.h>

#include "bl_jread.h"
#include "sync_ask.h"

#define T0 1798000000ULL

static SyncConf conf(void)
{
    SyncConf c;
    sync_conf_defaults(&c);
    c.enabled = true;
    c.time_requests = true;
    return c;
}

static void test_setting(void)
{
    SyncConf c;
    sync_conf_defaults(&c);
    CHECK(!c.time_requests);
    CHECK(sync_conf_parse(&c, "schema=3\ntime_requests=1\n", 25) && c.time_requests);
    char out[2048];
    const size_t n = sync_conf_write(&c, out, sizeof(out));
    CHECK(n && strstr(out, "\ntime_requests=1\n"));
}

static void test_blocker(void)
{
    SyncAsk a;
    sync_ask_init(&a);
    SyncConf c = conf();
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0) == SyncAskBlock_None);
    c.time_requests = false;   // said first, whatever else is wrong
    CHECK(sync_ask_blocker(&a, &c, false, true, false, 0) == SyncAskBlock_Disabled);
    c = conf();
    CHECK(sync_ask_blocker(&a, &c, false, false, true, T0) == SyncAskBlock_LinkOff);
    c.enabled = false;
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0) == SyncAskBlock_LinkOff);
    c = conf();
    c.policy = SyncPolicy_Off;
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0) == SyncAskBlock_PolicyOff);
    c = conf();
    c.remote_timer_writes = false;
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0) == SyncAskBlock_TimerWrites);
    c = conf();
    CHECK(sync_ask_blocker(&a, &c, true, true, true, T0) == SyncAskBlock_ReadOnly);
    CHECK(sync_ask_blocker(&a, &c, true, false, false, T0) == SyncAskBlock_NoLimit);
    CHECK(sync_ask_blocker(&a, &c, true, false, true, 0) == SyncAskBlock_Clock);
    CHECK(!strcmp(sync_ask_block_name(SyncAskBlock_Invalid), "invalid"));
}

static void test_life(void)
{
    SyncAsk a;
    sync_ask_init(&a);
    const SyncConf c = conf();
    sync_ask_make(&a, 30, T0, "2026-12-31", 7);
    CHECK(a.status == SyncAsk_Pending && strlen(a.id) == SYNC_ASK_ID_LEN && a.changes == 1);
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0 + 10) == SyncAskBlock_Pending);
    CHECK(sync_ask_match(&a, a.id) == SyncReason_None);
    CHECK(sync_ask_match(&a, "00000000") == SyncReason_NoRequest);
    CHECK(!sync_ask_tick(&a, true, T0 + SYNC_ASK_EXPIRE_S - 1, "2026-12-31"));
    CHECK(!sync_ask_tick(&a, true, T0 - 600, ""));   // the clock set back: kept
    CHECK(sync_ask_tick(&a, true, T0 + SYNC_ASK_EXPIRE_S, "2026-12-31") && a.status == SyncAsk_Expired);
    CHECK(sync_ask_match(&a, a.id) == SyncReason_Expired);
    CHECK(!sync_ask_grant(&a, 30, T0) && !sync_ask_decline(&a, T0));
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0 + SYNC_ASK_EXPIRE_S + 299) == SyncAskBlock_Cooldown);
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0 + SYNC_ASK_EXPIRE_S + 300) == SyncAskBlock_None);

    char first[SYNC_ASK_ID_LEN + 1];
    strcpy(first, a.id);
    sync_ask_make(&a, 15, T0 + 4000, "2026-12-31", 7);
    CHECK(strcmp(first, a.id) != 0);
    CHECK(sync_ask_tick(&a, true, T0 + 4001, "2027-01-01") && a.status == SyncAsk_Expired);
    sync_ask_make(&a, 15, T0 + 8000, "2027-01-01", 7);
    CHECK(sync_ask_tick(&a, false, T0 + 8001, "2027-01-01") && a.status == SyncAsk_Expired);
    sync_ask_make(&a, 15, T0 + 9000, "2027-01-01", 7);
    CHECK(sync_ask_decline(&a, T0 + 9001) && a.status == SyncAsk_Declined);
    CHECK(sync_ask_match(&a, a.id) == SyncReason_NoRequest);
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0 + 9002) == SyncAskBlock_Cooldown);
    sync_ask_make(&a, 15, T0 + 10000, "2027-01-01", 7);
    CHECK(sync_ask_grant(&a, 45, T0 + 10001) && a.status == SyncAsk_Granted && a.granted_min == 45);
    // Granted: the next one may be made at once.
    CHECK(sync_ask_blocker(&a, &c, true, false, true, T0 + 10002) == SyncAskBlock_None);
}

static void test_file(void)
{
    SyncAsk a, b;
    sync_ask_init(&a);
    sync_ask_make(&a, 30, T0, "2026-12-31", 1);
    sync_ask_told(&a);
    char out[SYNC_ASK_TEXT_MAX];
    size_t n = sync_ask_write(&a, out, sizeof(out));
    CHECK(n > 0);
    sync_ask_parse(&b, out, n);
    CHECK(b.status == SyncAsk_Pending && !strcmp(b.id, a.id) && b.ts == T0 && b.minutes == 30 && b.told && !strcmp(b.day, "2026-12-31"));
    CHECK(b.changes == 0);

    // Absent: no request.
    sync_ask_parse(&b, NULL, 0);
    CHECK(b.status == SyncAsk_None && !b.newer);
    // Unknown keys are kept and written back.
    const char *extra = "schema=1\nid=0123abcd\nstatus=pending\nminutes=15\nnote=later\n";
    sync_ask_parse(&b, extra, strlen(extra));
    n = sync_ask_write(&b, out, sizeof(out));
    CHECK(n && strstr(out, "note=later"));
    // A newer file: no request, never written over.
    const char *newer = "schema=2\nid=0123abcd\nstatus=pending\n";
    sync_ask_parse(&b, newer, strlen(newer));
    CHECK(b.status == SyncAsk_None && b.newer && !sync_ask_write(&b, out, sizeof(out)));
    const SyncConf c = conf();
    CHECK(sync_ask_blocker(&b, &c, true, false, true, T0) == SyncAskBlock_Newer);
    // Without its id a request cannot be answered.
    const char *noid = "schema=1\nstatus=pending\nid=XYZ\n";
    sync_ask_parse(&b, noid, strlen(noid));
    CHECK(b.status == SyncAsk_None);
}

static void test_document(void)
{
    SyncAsk a;
    sync_ask_init(&a);
    char out[256];
    CHECK(sync_ask_build(&a, "agent", out, sizeof(out)) == 0);
    sync_ask_make(&a, 30, T0, "2026-12-31", 1);
    const size_t n = sync_ask_build(&a, "agent", out, sizeof(out));
    CHECK(n > 0);
    BlJTok t[32];
    CHECK(bl_jread_parse(out, n, t, 32) > 0);
    CHECK(strstr(out, "\"schema\":1") && strstr(out, "\"status\":\"pending\"") && strstr(out, "\"minutes\":30") &&
          strstr(out, "\"expires_ts\":1798001800") && strstr(out, a.id));
}

int main(void)
{
    test_setting();
    test_blocker();
    test_life();
    test_file();
    test_document();
    return CHECK_DONE("ask: all tests passed");
}
