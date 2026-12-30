// sync_common: the play time the linked consoles share. What each console
// counts for (today's state, another day's, a console away and its buffer),
// this console's ceiling, the console that loses the broker, the record kept
// across a restart with its schema rule (absent, newer, unknown key), the
// settings that differ at the same revision, and the document.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "sync_common.h"

#define A "0a0a0a0a"   // the living room's console: this one
#define B "0b0b0b0b"   // the bedroom's
#define C "0c0c0c0c"
#define TODAY     "2026-12-29"
#define YESTERDAY "2026-12-28"
#define MIN_MS 60000ULL

static BlJTok g_toks[256];

typedef struct {
    SyncGroup       group;
    SyncGroupPeers  peers;
    SyncCommonState st;
    SyncCommonInput in;
    SyncCommonPlan  plan;
} World;

// A's group with B (and C when `three`) linked, as group.json says it.
static void world(World *w, const char *settings, bool three)
{
    char text[512];
    snprintf(text, sizeof(text), "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,%s%s\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}%s]}", settings,
             settings[0] ? "," : "", three ? ",{\"id\":\"" C "\",\"state\":\"linked\"}" : "");
    memset(w, 0, sizeof(*w));
    sync_group_parse(&w->group, text, strlen(text));
    sync_group_peers_clear(&w->peers);
    sync_common_state_clear(&w->st);
    w->in.group = &w->group;
    w->in.peers = &w->peers;
    // The day's limit the group shares, as the agent gives it: written here as
    // "quota_min" among the settings (it is rules.json's, not group.json's).
    const char *q = strstr(settings, "\"quota_min\":");
    w->in.limit_ok = q != NULL;
    w->in.limit_min = q ? (uint16_t)atoi(q + 12) : 0;
    w->in.date = TODAY;
    w->in.spent_ok = true;
    w->in.link = true;
    w->in.link_at_ms = 1000;
    w->in.now_ms = 10 * MIN_MS;
}

static void online(World *w, const char *console, bool on, uint64_t at)
{
    sync_group_peers_availability(&w->peers, &w->group, A, console, on ? "online" : "offline", on ? 6 : 7, at);
}

// Its state document: the console's own count, the timer's and the play log's (-1: left out).
static void state(World *w, const char *console, const char *date, int spent, int used, int activity)
{
    char timer[96] = "", text[320];
    size_t n = 0;
    if (used >= 0) n += (size_t)snprintf(timer + n, sizeof(timer) - n, "\"used_min\":%d", used);
    if (spent >= 0) n += (size_t)snprintf(timer + n, sizeof(timer) - n, "%s\"spent_raw_min\":%d", n ? "," : "", spent);
    n = (size_t)snprintf(text, sizeof(text), "{\"schema\":1,\"ts\":1798500000,\"local_date\":\"%s\",\"timer\":{%s}", date, timer);
    if (activity >= 0) n += (size_t)snprintf(text + n, sizeof(text) - n, ",\"activity_today\":{\"used_min\":%d}", activity);
    snprintf(text + n, sizeof(text) - n, "}");
    sync_group_peers_state(&w->peers, &w->group, A, console, text, strlen(text), g_toks, 256, w->in.now_ms);
}

static bool plan(World *w)
{
    return sync_common_plan(&w->in, &w->st, &w->plan);
}

// ---- no common time ----

static void test_off(void)
{
    World w;
    world(&w, "", false);   // a group, no quota
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 35, 35, 35);
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Off && !w.plan.apply);

    world(&w, "\"quota_min\":120", false);
    w.group.members[0].state = SyncMember_Asked;   // nobody linked yet
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Off && !w.plan.apply);

    w.in.group = NULL;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Off && !w.plan.apply);

    // A record of a common time that is over is forgotten.
    world(&w, "", false);
    snprintf(w.st.date, sizeof(w.st.date), "%s", TODAY);
    w.st.others_min = 30;
    CHECK(plan(&w));
    CHECK(!w.st.date[0] && w.st.others_min == -1 && w.st.lost_at_min == -1);
    CHECK(!plan(&w));
}

// ---- what the others count for ----

static void test_two_consoles(void)
{
    World w;
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 35, 35, 36);
    w.in.spent_s = 40 * 60 + 59;
    CHECK(plan(&w));   // the record takes the others' time
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.apply);
    CHECK(w.plan.quota_min == 120 && w.plan.offline_cap_min == 15 && w.plan.reserved_min == 0 && !w.plan.conflict);
    CHECK(w.plan.others_min == 35 && w.plan.limit_min == 85);
    CHECK(w.plan.own_min == 40 && w.plan.played_min == 75 && w.plan.left_min == 45);
    CHECK(w.plan.n_members == 1 && !strcmp(w.plan.members[0].id, B) && w.plan.members[0].how == SyncCommonHow_Live);
    CHECK(w.plan.members[0].online == 1 && w.plan.members[0].used_min == 35 && w.plan.members[0].buffer_min == 0);
    CHECK(!strcmp(w.st.date, TODAY) && w.st.others_min == 35 && w.st.lost_at_min == -1);
    CHECK(!plan(&w));   // the same readings: nothing to save

    // The other console played the whole quota and more: 0, never below.
    state(&w, B, TODAY, 150, 120, 150);
    plan(&w);
    CHECK(w.plan.apply && w.plan.limit_min == 0 && w.plan.left_min == 0 && w.plan.others_min == 150);

    // This console's own count not known: the ceiling holds, the sums are not told.
    state(&w, B, TODAY, 35, 35, 35);
    w.in.spent_ok = false;
    plan(&w);
    CHECK(w.plan.apply && w.plan.limit_min == 85 && w.plan.own_min == -1 && w.plan.played_min == -1 && w.plan.left_min == -1);
}

static void test_which_count(void)
{
    World w;
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 50, 35, 20);   // the console's own count first
    plan(&w);
    CHECK(w.plan.others_min == 50);
    state(&w, B, TODAY, -1, 35, 20);   // then the timer's
    plan(&w);
    CHECK(w.plan.others_min == 35);
    state(&w, B, TODAY, -1, -1, 20);   // then the play log's
    plan(&w);
    CHECK(w.plan.others_min == 20 && w.plan.members[0].how == SyncCommonHow_Live);
    state(&w, B, TODAY, -1, -1, -1);   // nothing told of today: nothing counted, and said so
    plan(&w);
    CHECK(w.plan.others_min == 0 && w.plan.limit_min == 120 && w.plan.members[0].how == SyncCommonHow_Unknown);
    CHECK(w.plan.status == SyncCommon_Degraded);
}

static void test_another_day(void)
{
    World w;
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, YESTERDAY, 110, 110, 110);   // asleep since yesterday, or its midnight has not come
    plan(&w);
    CHECK(w.plan.apply && w.plan.others_min == 0 && w.plan.limit_min == 120);
    CHECK(w.plan.members[0].how == SyncCommonHow_Stale && w.plan.members[0].used_min == -1);
    CHECK(w.plan.status == SyncCommon_Degraded);

    // The day cannot be told on this console: nothing is lowered.
    state(&w, B, TODAY, 110, 110, 110);
    w.in.date = "";
    CHECK(!plan(&w));
    CHECK(w.plan.status == SyncCommon_Waiting && !w.plan.apply);
    w.in.date = NULL;
    plan(&w);
    CHECK(!w.plan.apply);
    w.in.date = "today";
    plan(&w);
    CHECK(!w.plan.apply);
}

static void test_member_away(void)
{
    World w;
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 35, 35, 35);
    plan(&w);
    CHECK(w.plan.limit_min == 85);

    // Gone for a moment: nothing changes.
    online(&w, B, false, w.in.now_ms);
    w.in.now_ms += SYNC_COMMON_GRACE_MS - 1;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.limit_min == 85 && w.plan.members[0].buffer_min == 0 && w.plan.members[0].online == 0);

    // Lost: its offline buffer is set aside, on top of what it told.
    w.in.now_ms += 1;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Degraded && w.plan.members[0].how == SyncCommonHow_Away);
    CHECK(w.plan.members[0].used_min == 35 && w.plan.members[0].buffer_min == 15 && w.plan.members[0].counted_min == 50);
    CHECK(w.plan.others_min == 50 && w.plan.limit_min == 70);

    // Back, having played 10 of them alone: the rest returns to the group.
    online(&w, B, true, w.in.now_ms);
    state(&w, B, TODAY, 45, 45, 45);
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.others_min == 45 && w.plan.limit_min == 75);

    // Away since yesterday: only its buffer counts.
    world(&w, "\"quota_min\":120,\"offline_cap_min\":20", false);
    online(&w, B, false, 2000);
    state(&w, B, YESTERDAY, 100, 100, 100);
    plan(&w);
    CHECK(w.plan.members[0].how == SyncCommonHow_Away && w.plan.others_min == 20 && w.plan.limit_min == 100);

    // A member nothing was ever heard of: away too, once the retained documents had the time to come.
    world(&w, "\"quota_min\":120", false);
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Degraded && w.plan.members[0].how == SyncCommonHow_Away && w.plan.members[0].online == -1);
    CHECK(w.plan.limit_min == 105);

    // A buffer of 0: a lost console costs the others nothing (and may play nothing alone).
    world(&w, "\"quota_min\":120,\"offline_cap_min\":0", false);
    plan(&w);
    CHECK(w.plan.offline_cap_min == 0 && w.plan.limit_min == 120 && w.plan.status == SyncCommon_Degraded);
}

static void test_three_and_reserved(void)
{
    World w;
    world(&w, "\"quota_min\":180,\"reserved_min\":45", true);
    online(&w, B, true, 2000);
    online(&w, C, false, 2000);
    state(&w, B, TODAY, 30, 30, 30);
    state(&w, C, TODAY, 20, 20, 20);
    plan(&w);
    // 45 kept for the console that never comes online, 30 on B, 20 + 15 for C.
    CHECK(w.plan.n_members == 2 && w.plan.reserved_min == 45);
    CHECK(w.plan.others_min == 45 + 30 + 35 && w.plan.limit_min == 70);
    CHECK(w.plan.status == SyncCommon_Degraded);
}

// ---- this console loses the broker ----

static void test_isolated(void)
{
    World w;
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 35, 35, 35);
    w.in.spent_s = 40 * 60;
    plan(&w);
    CHECK(w.plan.limit_min == 85 && w.st.lost_at_min == -1);

    // The link goes (the agent forgets who is online): for a moment, the last limit stays.
    sync_group_peers_link_lost(&w.peers, w.in.now_ms);
    w.in.link = false;
    w.in.link_at_ms = w.in.now_ms;
    w.in.now_ms += MIN_MS;
    w.in.spent_s = 41 * 60;
    CHECK(plan(&w));   // what it had played when the link went is noted
    CHECK(w.plan.status == SyncCommon_Waiting && w.plan.apply && w.plan.limit_min == 85);
    CHECK(w.st.lost_at_min == 41 && w.st.others_min == 35);
    CHECK(w.plan.members[0].online == -1 && w.plan.members[0].buffer_min == 0);

    // Alone for good: 15 minutes beyond what it had played, no more.
    w.in.now_ms += MIN_MS;
    w.in.spent_s = 42 * 60;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.apply && w.plan.limit_min == 56 && w.plan.left_min == 14);
    CHECK(w.st.lost_at_min == 41);

    // The agent restarts, still alone: the record gives the same ceiling, not the buffer again.
    char text[SYNC_COMMON_STATE_MAX];
    const size_t n = sync_common_state_write(&w.st, text, sizeof(text));
    CHECK(n && !strcmp(text, "schema=1\ndate=" TODAY "\nothers=35\nlost_at=41\n"));
    sync_group_peers_clear(&w.peers);
    sync_common_state_parse(&w.st, text, n);
    w.in.link_at_ms = w.in.now_ms = 1000;
    w.in.spent_s = 50 * 60;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Waiting && w.plan.limit_min == 85);   // a moment for the network to come
    w.in.now_ms += SYNC_COMMON_GRACE_MS;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.limit_min == 56 && w.plan.left_min == 6);

    // What was left to the group was less than the buffer: that is all it gets.
    w.st.others_min = 70;
    plan(&w);
    CHECK(w.plan.limit_min == 50 && w.plan.left_min == 0);
    w.st.others_min = 35;

    // A new day, still alone: nothing is known of the others, the buffer is the day's.
    w.in.date = "2026-12-30";
    w.in.spent_s = 0;
    CHECK(plan(&w));
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.apply && w.plan.others_min == 0 && w.plan.limit_min == 15);
    CHECK(!strcmp(w.st.date, "2026-12-30") && w.st.others_min == -1 && w.st.lost_at_min == 0);
    w.in.date = TODAY;
    snprintf(w.st.date, sizeof(w.st.date), "%s", TODAY);
    w.st.others_min = 35;
    w.st.lost_at_min = 41;

    // The link is back: the last sum stands until the others have told theirs, and a link that goes
    // again at once does not give the buffer a second time.
    w.in.link = true;
    w.in.link_at_ms = w.in.now_ms;
    w.in.now_ms += 1000;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Waiting && w.plan.limit_min == 85 && w.st.lost_at_min == 41);
    online(&w, B, true, w.in.now_ms);
    state(&w, B, TODAY, 60, 60, 60);
    w.in.now_ms = w.in.link_at_ms + SYNC_COMMON_SETTLE_MS;
    CHECK(plan(&w));
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.others_min == 60 && w.plan.limit_min == 60 && w.st.lost_at_min == -1);

    // Alone without knowing its own count: the others' time holds, no buffer can be measured.
    w.in.link = false;
    w.in.link_at_ms = w.in.now_ms;
    w.in.now_ms += SYNC_COMMON_GRACE_MS;
    w.in.spent_ok = false;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.limit_min == 60 && w.st.lost_at_min == -1);
}

static void test_started_alone(void)
{
    // A console that starts without the broker and without a record: nothing is lowered at first,
    // then only its buffer is known.
    World w;
    world(&w, "\"quota_min\":120,\"reserved_min\":30", false);
    w.in.link = false;
    w.in.link_at_ms = w.in.now_ms = 5000;
    w.in.spent_s = 10 * 60;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Waiting && !w.plan.apply && w.plan.others_min == -1 && w.st.lost_at_min == 10);
    w.in.now_ms += SYNC_COMMON_GRACE_MS;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.apply && w.plan.others_min == 30 && w.plan.limit_min == 25);

    // Just joined, nothing remembered: nothing is lowered until the others have told theirs.
    world(&w, "\"quota_min\":120", false);
    w.in.link_at_ms = w.in.now_ms = 5000;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Waiting && !w.plan.apply);
}

// ---- the settings ----

static void test_conflict(void)
{
    World w;
    world(&w, "\"quota_min\":120,\"offline_cap_min\":20", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 10, 10, 10);
    // B's card: the same group and revision, another buffer and reserve.
    const char *card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"offline_cap_min\":30,\"reserved_min\":10,"
                       "\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(w.plan.conflict && w.plan.quota_min == 120 && w.plan.offline_cap_min == 20 && w.plan.reserved_min == 10);
    CHECK(w.plan.others_min == 20 && w.plan.limit_min == 100);

    // A lower revision is no conflict: that console takes ours at its next look.
    card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":2,\"offline_cap_min\":30,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(!w.plan.conflict && w.plan.quota_min == 120 && w.plan.limit_min == 110);

    // The same settings: none either.
    card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"offline_cap_min\":20,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(!w.plan.conflict);
    // The day's limit told differently by a linked console (it has not taken
    // the group's yet): the agent gives the lower one, the document says so.
    w.in.limit_min = 90;
    w.in.limit_differs = true;
    plan(&w);
    CHECK(w.plan.conflict && w.plan.quota_min == 90 && w.plan.apply && w.plan.limit_min == 80);
    // A day without a limit shares nothing, whatever the consoles tell.
    w.in.limit_ok = false;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Off && !w.plan.conflict && !w.plan.apply);
    // A limit of 0 minutes is one: nobody plays today.
    w.in.limit_ok = true;
    w.in.limit_min = 0;
    w.in.limit_differs = false;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.apply && w.plan.limit_min == 0);
}

// ---- the group's extra time ----

static void test_extra(void)
{
    World w;
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" TODAY "\"", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 60, 60, 60);
    w.in.spent_s = 60 * 60;
    plan(&w);
    // The quota is used up; the 30 minutes are the group's, once: this console may play them...
    CHECK(w.plan.status == SyncCommon_Ok && w.plan.quota_min == 120 && w.plan.extra_min == 30);
    CHECK(w.plan.apply && w.plan.limit_min == 90 && w.plan.left_min == 30 && w.plan.played_min == 120);
    // ... and once the other one has, nothing is left of them here.
    state(&w, B, TODAY, 90, 90, 90);
    plan(&w);
    CHECK(w.plan.limit_min == 60 && w.plan.left_min == 0 && w.plan.played_min == 150);
    // Both played some: the group's total stays at the quota plus the extra time.
    state(&w, B, TODAY, 75, 75, 75);
    w.in.spent_s = 70 * 60;
    plan(&w);
    CHECK(w.plan.limit_min == 75 && w.plan.left_min == 5);

    // Of another day (yesterday's, kept in the file): nothing more today.
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" YESTERDAY "\"", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 60, 60, 60);
    plan(&w);
    CHECK(w.plan.extra_min == 0 && w.plan.limit_min == 60);
    // The day not known: nothing is lowered, as without extra time.
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" TODAY "\"", false);
    w.in.date = "";
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Waiting && !w.plan.apply && w.plan.extra_min == 0);

    // What the group shares never goes beyond a day.
    world(&w, "\"quota_min\":1400,\"extra_min\":180,\"extra_date\":\"" TODAY "\"", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 0, 0, 0);
    plan(&w);
    CHECK(w.plan.extra_min == 180 && w.plan.limit_min == SYNC_GROUP_QUOTA_MAX);

    // A console away keeps its buffer set aside, the extra time on top of the quota.
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" TODAY "\"", false);
    online(&w, B, false, 2000);
    state(&w, B, TODAY, 35, 35, 35);
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Degraded && w.plan.others_min == 50 && w.plan.limit_min == 100);
    // This console alone: its own buffer still bounds it.
    w.in.spent_s = 40 * 60;
    plan(&w);
    w.in.link = false;
    w.in.link_at_ms = w.in.now_ms;
    w.in.now_ms += 3 * MIN_MS;
    plan(&w);
    CHECK(w.plan.status == SyncCommon_Isolated && w.plan.limit_min == 55);

    // Two consoles at the same revision that do not tell the same extra time: the lower one, and a conflict.
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" TODAY "\"", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 10, 10, 10);
    const char *card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"quota_min\":120,\"extra_min\":15,\"extra_date\":\"" TODAY "\","
                       "\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(w.plan.conflict && w.plan.extra_min == 15 && w.plan.limit_min == 125);
    card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"quota_min\":120,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(w.plan.conflict && w.plan.extra_min == 0 && w.plan.limit_min == 110);
    // The other one's is of yesterday and this one has none today: they agree.
    world(&w, "\"quota_min\":120", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 10, 10, 10);
    card = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":3,\"quota_min\":120,\"extra_min\":15,\"extra_date\":\"" YESTERDAY "\","
           "\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&w.peers, &w.group, A, B, card, strlen(card));
    plan(&w);
    CHECK(!w.plan.conflict && w.plan.extra_min == 0 && w.plan.limit_min == 110);

    // The document tells it.
    char doc[SYNC_COMMON_DOC_MAX];
    world(&w, "\"quota_min\":120,\"extra_min\":30,\"extra_date\":\"" TODAY "\"", false);
    online(&w, B, true, 2000);
    state(&w, B, TODAY, 60, 60, 60);
    w.in.spent_s = 60 * 60;
    plan(&w);
    CHECK(sync_common_build(&w.plan, &w.group, TODAY, doc, sizeof(doc)));
    CHECK(strstr(doc, "\"quota_min\":120,\"offline_cap_min\":15,\"reserved_min\":0,\"extra_min\":30,\"conflict\":false,\"applied\":true,\"limit_min\":90,"));
}

// ---- the record ----

static void test_record(void)
{
    SyncCommonState s;
    char out[SYNC_COMMON_STATE_MAX];
    // Absent: nothing known, and it may be written.
    sync_common_state_parse(&s, "", 0);
    CHECK(!s.date[0] && s.others_min == -1 && s.lost_at_min == -1 && sync_common_state_may_write(&s));
    CHECK(sync_common_state_write(&s, out, sizeof(out)) && !strcmp(out, "schema=1\n"));

    // An unknown key is kept as read.
    const char *text = "schema=1\ndate=" TODAY "\nothers=35\nfuture=yes\n";
    sync_common_state_parse(&s, text, strlen(text));
    CHECK(!strcmp(s.date, TODAY) && s.others_min == 35 && s.lost_at_min == -1);
    CHECK(sync_common_state_write(&s, out, sizeof(out)) && !strcmp(out, "schema=1\ndate=" TODAY "\nothers=35\nfuture=yes\n"));

    // A newer schema: as if absent, and never written over.
    text = "schema=2\ndate=" TODAY "\nothers=35\nlost_at=20\n";
    sync_common_state_parse(&s, text, strlen(text));
    CHECK(!s.date[0] && s.others_min == -1 && s.lost_at_min == -1 && !sync_common_state_may_write(&s));
    CHECK(sync_common_state_write(&s, out, sizeof(out)) == 0);

    // Values that are not minutes, a day that is not one: not known.
    text = "schema=1\ndate=tomorrow\nothers=35\n";
    sync_common_state_parse(&s, text, strlen(text));
    CHECK(!s.date[0] && s.others_min == -1);
    text = "schema=1\ndate=" TODAY "\nothers=-4\nlost_at=12x\n";
    sync_common_state_parse(&s, text, strlen(text));
    CHECK(!strcmp(s.date, TODAY) && s.others_min == -1 && s.lost_at_min == -1);
    CHECK(sync_common_state_write(&s, out, 8) == 0);   // no room
}

// ---- the document ----

static void test_document(void)
{
    World w;
    char doc[SYNC_COMMON_DOC_MAX];
    world(&w, "\"quota_min\":120", false);
    online(&w, B, false, 2000);
    state(&w, B, TODAY, 35, 35, 35);
    w.in.spent_s = 40 * 60;
    plan(&w);
    CHECK(sync_common_build(&w.plan, &w.group, TODAY, doc, sizeof(doc)));
    CHECK(!strcmp(doc, "{\"schema\":1,\"group\":\"7f3a9c21\",\"active\":true,\"status\":\"degraded\",\"local_date\":\"" TODAY "\","
                       "\"quota_min\":120,\"offline_cap_min\":15,\"reserved_min\":0,\"extra_min\":0,\"conflict\":false,\"applied\":true,\"limit_min\":70,"
                       "\"own_min\":40,\"others_min\":50,\"played_min\":90,\"left_min\":30,"
                       "\"members\":[{\"id\":\"" B "\",\"online\":false,\"how\":\"away\",\"used_min\":35,\"buffer_min\":15,\"counted_min\":50}]}"));

    // No common time: the document says so, with nothing of a time.
    SyncGroup none;
    sync_group_clear(&none);
    w.in.group = &none;
    plan(&w);
    CHECK(sync_common_build(&w.plan, &none, TODAY, doc, sizeof(doc)));
    CHECK(!strcmp(doc, "{\"schema\":1,\"group\":null,\"active\":false,\"status\":\"off\",\"local_date\":\"" TODAY "\","
                       "\"quota_min\":null,\"offline_cap_min\":null,\"reserved_min\":null,\"extra_min\":null,\"conflict\":false,\"applied\":false,\"limit_min\":null,"
                       "\"own_min\":null,\"others_min\":null,\"played_min\":null,\"left_min\":null,\"members\":[]}"));
    CHECK(sync_common_build(&w.plan, &none, TODAY, doc, 40) == 0);

    // Seven members, every one away: it fits.
    char text[512] = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"quota_min\":1440,\"offline_cap_min\":1440,\"reserved_min\":1440,\"members\":[";
    for (int i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s{\"id\":\"0000000%d\",\"state\":\"linked\"}", i ? "," : "", i + 1);
    snprintf(text + strlen(text), sizeof(text) - strlen(text), "]}");
    sync_group_parse(&w.group, text, strlen(text));
    CHECK(w.group.valid && w.group.n_members == SYNC_GROUP_MEMBERS_MAX);
    sync_group_peers_clear(&w.peers);
    w.in.group = &w.group;
    plan(&w);
    CHECK(w.plan.n_members == SYNC_GROUP_MEMBERS_MAX && w.plan.limit_min == 0);
    const size_t n = sync_common_build(&w.plan, &w.group, TODAY, doc, sizeof(doc));
    CHECK(n && n < 1100);

    CHECK(!strcmp(sync_common_status_name(SyncCommon_Isolated), "isolated") && !strcmp(sync_common_how_name(SyncCommonHow_Stale), "stale"));
    CHECK(!strcmp(sync_common_status_name((SyncCommonStatus)9), "") && !strcmp(sync_common_how_name((SyncCommonHow)9), ""));
}

int main(void)
{
    test_off();
    test_two_consoles();
    test_which_count();
    test_another_day();
    test_member_away();
    test_three_and_reserved();
    test_isolated();
    test_started_alone();
    test_conflict();
    test_extra();
    test_record();
    test_document();
    return CHECK_DONE("common: all checks passed");
}
