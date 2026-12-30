// sync_time: the play-time settings the linked consoles keep the same. The
// card's object read and written (absent, unusable, unknown keys), what makes
// two settings the same, the stricter of two, the agent's record with its
// schema rule (absent, newer, unknown key), and the plan: who tells, who takes,
// the last change winning, the console that asked, two changes at once.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_time.h"

// A week of 60 minutes a day, 120 at the week-end, nothing else set.
static SyncTime week(uint32_t rev)
{
    SyncTime t;
    sync_time_clear(&t);
    t.set = true;
    t.rev = rev;
    for (int d = 0; d < 7; d++) t.days[d] = (uint16_t)(d == 0 || d == 6 ? 120 : 60);
    t.week_first_day = 1;
    return t;
}

static SyncTime read(const char *text)
{
    BlJTok toks[SYNC_TIME_TOKENS];
    const int n = bl_jread_parse(text, strlen(text), toks, SYNC_TIME_TOKENS);
    SyncTime t;
    sync_time_read(&t, text, toks, n, 0);
    return t;
}

static size_t put(const SyncTime *t, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    sync_time_put(&j, t);
    return bl_json_end(&j);
}

static void test_object(void)
{
    char out[320];
    SyncTime t = week(7);
    CHECK(put(&t, out, sizeof(out)) &&
          !strcmp(out, "{\"rev\":7,\"days\":[120,60,60,60,60,60,120],\"week_budget_min\":0,\"week_first_day\":1,\"breaks\":null,\"bedtime\":null}"));
    SyncTime back = read(out);
    CHECK(back.set && back.rev == 7 && back.days[0] == 120 && back.days[3] == 60 && !back.breaks && back.bed == -1 && sync_time_same(&t, &back));

    t.week_budget_min = 420;
    t.week_first_day = 0;
    t.breaks = true;
    t.break_interval_min = 30;
    t.break_pause_min = 5;
    t.bed = 1;
    t.bed_start = 21 * 60;
    t.bed_end = 7 * 60;
    t.days[2] = SYNC_TIME_NOLIMIT;
    CHECK(put(&t, out, sizeof(out)) &&
          !strcmp(out, "{\"rev\":7,\"days\":[120,60,1440,60,60,60,120],\"week_budget_min\":420,\"week_first_day\":0,"
                       "\"breaks\":{\"interval\":30,\"pause\":5},\"bedtime\":{\"on\":true,\"start\":1260,\"end\":420}}"));
    back = read(out);
    CHECK(back.set && back.week_budget_min == 420 && back.week_first_day == 0 && back.breaks && back.break_interval_min == 30 && back.break_pause_min == 5);
    CHECK(back.bed == 1 && back.bed_start == 1260 && back.bed_end == 420 && back.days[2] == SYNC_TIME_NOLIMIT && sync_time_same(&t, &back));
    t.bed_end = SYNC_TIME_END_UNKNOWN;   // a firmware that does not tell when play is allowed again
    CHECK(put(&t, out, sizeof(out)) && strstr(out, "\"bedtime\":{\"on\":true,\"start\":1260,\"end\":null}"));
    back = read(out);
    CHECK(back.bed == 1 && back.bed_end == SYNC_TIME_END_UNKNOWN);
    t.bed = 0;
    CHECK(put(&t, out, sizeof(out)) && strstr(out, "\"bedtime\":{\"on\":false}"));
    CHECK(read(out).bed == 0);
    char tiny[16];
    CHECK(put(&t, tiny, sizeof(tiny)) == 0);

    // Unknown keys are skipped, at any depth; the first day of the week is Monday when not said.
    back = read("{\"later\":{\"x\":[1,2]},\"rev\":2,\"days\":[1,2,3,4,5,6,7],\"breaks\":{\"interval\":20,\"pause\":5,\"sound\":true},\"bedtime\":{\"on\":true,\"start\":1200,\"days\":[1]}}");
    CHECK(back.set && back.rev == 2 && back.days[6] == 7 && back.week_first_day == 1 && back.breaks && back.bed == 1 && back.bed_end == SYNC_TIME_END_UNKNOWN);
    // Not told: no object, no seven days, a day out of range, a revision that is not one.
    CHECK(!read("null").set && !read("{}").set && !read("{\"rev\":1}").set);
    CHECK(!read("{\"rev\":1,\"days\":[1,2,3,4,5,6]}").set && !read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7,8]}").set);
    CHECK(!read("{\"rev\":1,\"days\":[1,2,3,4,5,6,1441]}").set && !read("{\"rev\":1,\"days\":[1,2,3,4,5,6,-1]}").set);
    CHECK(!read("{\"rev\":1,\"days\":[1,2,3,\"4\",5,6,7]}").set && !read("{\"rev\":-1,\"days\":[1,2,3,4,5,6,7]}").set);
    CHECK(!read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"week_budget_min\":20000}").set && !read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"week_first_day\":7}").set);
    // Pauses or a bedtime this version cannot use are none, and not told: the rest stands.
    back = read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"breaks\":{\"interval\":5,\"pause\":5},\"bedtime\":{\"on\":true,\"start\":2000}}");
    CHECK(back.set && !back.breaks && back.bed == -1);
    back = read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"breaks\":7,\"bedtime\":\"21:00\"}");
    CHECK(back.set && !back.breaks && back.bed == -1);
}

static void test_same_and_stricter(void)
{
    SyncTime a = week(1), b = week(9);
    CHECK(sync_time_same(&a, &b));   // the revision is not a setting
    b.days[3] = 45;
    CHECK(!sync_time_same(&a, &b));
    b = a;
    b.week_first_day = 0;            // only a weekly limit makes the week's first day matter
    CHECK(sync_time_same(&a, &b));
    a.week_budget_min = b.week_budget_min = 300;
    CHECK(!sync_time_same(&a, &b));
    b = a;
    b.breaks = true;
    b.break_interval_min = 30;
    b.break_pause_min = 5;
    CHECK(!sync_time_same(&a, &b));
    // A bedtime one of the two does not tell is not compared; told by both, it is.
    b = a;
    b.bed = 1;
    b.bed_start = 1260;
    CHECK(sync_time_same(&a, &b));
    a.bed = 0;
    CHECK(!sync_time_same(&a, &b));
    a.bed = 1;
    a.bed_start = 1260;
    a.bed_end = 420;
    CHECK(sync_time_same(&a, &b));   // its end told by one only
    b.bed_end = 360;
    CHECK(!sync_time_same(&a, &b));
    SyncTime none;
    sync_time_clear(&none);
    CHECK(!sync_time_same(&a, &none) && !sync_time_same(&none, &none));

    // Filled from what the console holds: only what was not told.
    SyncTime t = week(4), local = week(0);
    local.bed = 1;
    local.bed_start = 1230;
    local.bed_end = 390;
    local.week_first_day = 0;
    sync_time_fill(&t, &local);
    CHECK(t.rev == 4 && t.bed == 1 && t.bed_start == 1230 && t.bed_end == 390 && t.week_first_day == 0);
    t = week(4);
    t.bed = 0;
    t.week_budget_min = 300;
    sync_time_fill(&t, &local);
    CHECK(t.bed == 0 && t.week_first_day == 1);

    // The stricter of each setting.
    a = week(3);
    b = week(3);
    a.days[1] = 30;
    b.days[2] = 0;
    b.days[4] = SYNC_TIME_NOLIMIT;
    b.week_budget_min = 300;
    b.week_first_day = 0;
    b.breaks = true;
    b.break_interval_min = 30;
    b.break_pause_min = 5;
    b.bed = 1;
    b.bed_start = 21 * 60;
    b.bed_end = 6 * 60;
    sync_time_stricter(&a, &b);
    CHECK(a.rev == 3 && a.days[1] == 30 && a.days[2] == 0 && a.days[4] == 60 && a.days[0] == 120);
    CHECK(a.week_budget_min == 300 && a.week_first_day == 0 && a.breaks && a.break_interval_min == 30 && a.bed == 1 && a.bed_start == 1260 && a.bed_end == 360);
    SyncTime c = week(3);
    c.week_budget_min = 600;
    c.breaks = true;
    c.break_interval_min = 20;
    c.break_pause_min = 3;
    c.bed = 1;
    c.bed_start = 20 * 60 + 30;   // earlier
    c.bed_end = 7 * 60;           // later
    sync_time_stricter(&a, &c);
    CHECK(a.week_budget_min == 300 && a.break_interval_min == 20 && a.break_pause_min == 3 && a.bed_start == 1230 && a.bed_end == 420);
    c.bed = 0;                    // a bedtime off on one console does not take the other's off
    c.breaks = false;
    sync_time_stricter(&a, &c);
    CHECK(a.bed == 1 && a.breaks);
    // The order does not matter: every console works out the same.
    SyncTime x = week(1), y = week(1), xy, yx;
    x.days[0] = 90;
    x.bed = 1;
    x.bed_start = 1320;
    x.bed_end = 360;
    y.days[5] = 15;
    y.week_budget_min = 200;
    y.breaks = true;
    y.break_interval_min = 25;
    y.break_pause_min = 5;
    xy = x;
    sync_time_stricter(&xy, &y);
    yx = y;
    sync_time_stricter(&yx, &x);
    CHECK(sync_time_same(&xy, &yx) && xy.days[0] == 90 && xy.days[5] == 15 && xy.bed == yx.bed && xy.bed_start == yx.bed_start);
}

static void test_record(void)
{
    SyncTimeState s;
    sync_time_state_parse(&s, "", 0);   // absent
    CHECK(!s.known && !s.newer && !s.last.set);
    char out[SYNC_TIME_STATE_MAX];
    CHECK(sync_time_state_write(&s, out, sizeof(out)) == 0);   // nothing known: nothing to keep

    s.known = true;
    s.last = week(12);
    s.last.bed = 1;
    s.last.bed_start = 1260;
    s.last.bed_end = 420;
    size_t n = sync_time_state_write(&s, out, sizeof(out));
    CHECK(n && strstr(out, "{\"schema\":1,\"time\":{\"rev\":12,") == out);
    SyncTimeState back;
    sync_time_state_parse(&back, out, n);
    CHECK(back.known && back.last.rev == 12 && sync_time_same(&back.last, &s.last) && back.last.bed_end == 420);

    // An unknown key is skipped; a record without its settings, or not JSON, is none.
    const char *more = "{\"schema\":1,\"later\":[1,{\"a\":2}],\"time\":{\"rev\":3,\"days\":[1,2,3,4,5,6,7],\"new\":true}}";
    sync_time_state_parse(&back, more, strlen(more));
    CHECK(back.known && back.last.rev == 3 && back.last.days[6] == 7);
    sync_time_state_parse(&back, "{\"schema\":1}", 12);
    CHECK(!back.known && !back.newer);
    sync_time_state_parse(&back, "rev=3\n", 6);
    CHECK(!back.known && !back.newer);
    sync_time_state_parse(&back, "{\"time\":{\"rev\":3,\"days\":[1,2,3,4,5,6,7]}}", 41);   // no schema: not ours
    CHECK(!back.known);
    // A newer schema: nothing read, and never written over.
    const char *newer = "{\"schema\":2,\"time\":{\"rev\":3,\"days\":[1,2,3,4,5,6,7]}}";
    sync_time_state_parse(&back, newer, strlen(newer));
    CHECK(!back.known && back.newer && sync_time_state_write(&back, out, sizeof(out)) == 0);
    // Kept in memory all the same: the plan goes on, the file stays the newer version's.
    SyncTimePlan p;
    SyncTime local = week(0);
    sync_time_plan(&local, &back, NULL, 0, false, &p);
    sync_time_done(&back, &p);
    CHECK(back.known && back.newer && sync_time_state_write(&back, out, sizeof(out)) == 0);
    char tiny[24];
    CHECK(sync_time_state_write(&s, tiny, sizeof(tiny)) == 0);
}

static void test_plan(void)
{
    SyncTimeState st;
    SyncTimePlan p;
    sync_time_state_clear(&st);
    SyncTime local = week(0), b = week(0), c = week(0), none;
    sync_time_clear(&none);
    const SyncTime *others[3] = { &b, &c, NULL };

    // What the console holds cannot be read: nothing is done, whatever the others tell.
    b.rev = 9;
    sync_time_plan(&none, &st, others, 1, true, &p);
    CHECK(p.act == SyncTimeAct_None);

    // Just linked, the group has settings: this console takes them.
    b = week(4);
    b.days[1] = 45;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Take && p.from == 0 && p.write && p.set.rev == 4 && p.set.days[1] == 45);
    sync_time_done(&st, &p);
    CHECK(st.known && st.last.rev == 4);
    local = p.set;   // written
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_None);

    // Just linked, nothing set in the group yet: its own at revision 0, to start from.
    sync_time_state_clear(&st);
    b = week(0);
    local = week(0);
    local.days[1] = 30;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 0 && !p.write);
    sync_time_plan(&local, &st, NULL, 0, false, &p);   // and with no card read yet
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 0);
    sync_time_done(&st, &p);

    // The console that asked gives its settings: above every revision seen.
    b = week(6);
    sync_time_plan(&local, &st, others, 1, true, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 7 && p.set.days[1] == 30 && !p.write);
    sync_time_done(&st, &p);
    // ...and the one that joined takes them.
    SyncTimeState st_b;
    sync_time_state_clear(&st_b);
    st_b.known = true;
    st_b.last = b;
    const SyncTime told = st.last;
    const SyncTime *from_a[1] = { &told };
    sync_time_plan(&b, &st_b, from_a, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Take && p.set.rev == 7 && p.set.days[1] == 30 && p.write);

    // A change here: a new revision, the last change wins.
    b = st.last;
    local.days[5] = 90;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 8 && p.set.days[5] == 90);
    sync_time_done(&st, &p);
    // Any setting counts as a change.
    local.breaks = true;
    local.break_interval_min = 30;
    local.break_pause_min = 5;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 9 && p.set.breaks);
    sync_time_done(&st, &p);
    local.week_budget_min = 300;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 10);
    sync_time_done(&st, &p);
    local.bed = 1;
    local.bed_start = 1260;
    local.bed_end = 420;
    sync_time_plan(&local, &st, others, 1, false, &p);   // a bedtime it could not tell before: told, no new revision
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 10 && p.set.bed == 1);
    sync_time_done(&st, &p);
    local.bed_start = 1230;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 11 && p.set.bed_start == 1230);
    sync_time_done(&st, &p);
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_None);

    // A linked console is ahead: taken whole, a change made here meanwhile is lost (it was not the last).
    b = week(15);
    b.days[0] = 10;
    local.days[3] = 5;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Take && p.set.rev == 15 && p.set.days[0] == 10 && p.set.days[3] == 60 && p.write);
    CHECK(p.set.bed == 1 && p.set.bed_start == 1230);   // it tells no bedtime: this console keeps its own
    sync_time_done(&st, &p);
    local = p.set;
    // Already the same here: the revision is taken, nothing to write.
    b.rev = 16;
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Take && p.set.rev == 16 && !p.write);
    sync_time_done(&st, &p);
    // A lower revision changes nothing: that console takes ours.
    b = week(3);
    sync_time_plan(&local, &st, others, 1, false, &p);
    CHECK(p.act == SyncTimeAct_None);

    // Three consoles: the highest revision among them.
    b = week(20);
    c = week(22);
    c.days[2] = 15;
    sync_time_plan(&local, &st, others, 2, false, &p);
    CHECK(p.act == SyncTimeAct_Take && p.from == 1 && p.set.rev == 22 && p.set.days[2] == 15);
    sync_time_done(&st, &p);
    local = p.set;

    // The same revision, told differently (two changed at once): the stricter of each, a new revision, on every console.
    b = local;
    b.days[4] = 20;
    c = local;
    c.days[4] = 40;
    c.days[1] = 10;
    sync_time_plan(&local, &st, others, 2, false, &p);
    CHECK(p.act == SyncTimeAct_Merge && p.set.rev == 23 && p.set.days[4] == 20 && p.set.days[1] == 10 && p.write && p.from == -1);
    // The console that already holds the stricter tells the new revision without writing.
    SyncTimeState st_s;
    sync_time_state_clear(&st_s);
    st_s.known = true;
    st_s.last = local;
    SyncTime strict = local, loose = local;
    strict.days[4] = 20;
    st_s.last = strict;
    const SyncTime *one[1] = { &loose };
    sync_time_plan(&strict, &st_s, one, 1, false, &p);
    CHECK(p.act == SyncTimeAct_Merge && p.set.rev == 23 && !p.write);
    // A console that tells nothing (an older version) is left out.
    others[0] = &none;
    others[1] = NULL;
    sync_time_plan(&local, &st, others, 2, false, &p);
    CHECK(p.act == SyncTimeAct_None);
    CHECK(!strcmp(sync_time_act_name(SyncTimeAct_Take), "take") && !strcmp(sync_time_act_name(SyncTimeAct_None), "none"));
}

// A bedtime that differs from day to day, and what the console does when the
// time is up: told beside `bedtime`, which stays null for an older reader.
static void test_days_and_modes(void)
{
    uint16_t start[7], end[7];
    for (int d = 0; d < 7; d++) {
        start[d] = 1260;
        end[d] = 420;
    }
    start[5] = start[6] = 1350;
    SyncTime t = week(2);
    sync_time_set_bed_days(&t, 0x7E, start, end);   // Sunday off
    CHECK(t.bed == SYNC_TIME_BED_BY_DAY);
    t.warn_only = 0;
    t.alarm_off = 1;
    char out[512];
    CHECK(put(&t, out, sizeof(out)) &&
          strstr(out, "\"bedtime\":null,\"bed_days\":[null,[1260,420],[1260,420],[1260,420],[1260,420],[1350,420],[1350,420]],"
                      "\"warn_only\":false,\"alarm_off\":true}"));
    SyncTime back = read(out);
    CHECK(back.set && back.bed == SYNC_TIME_BED_BY_DAY && back.warn_only == 0 && back.alarm_off == 1 && sync_time_same(&t, &back));
    bool on = true;
    uint16_t s = 0, e = 0;
    CHECK(sync_time_bed_day(&back, 0, &on, &s, &e) && !on);
    CHECK(sync_time_bed_day(&back, 5, &on, &s, &e) && on && s == 1350 && e == 420);

    // The same bedtime every day is told as before; none at all too.
    sync_time_set_bed_days(&t, 0x7F, end, end);
    CHECK(t.bed == 1 && t.bed_start == 420 && t.bed_end == 420);
    sync_time_set_bed_days(&t, 0, start, end);
    CHECK(t.bed == 0);
    // An older version's object tells none of the new settings.
    back = read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"bedtime\":{\"on\":true,\"start\":1260,\"end\":null}}");
    CHECK(back.set && back.bed == 1 && back.warn_only == -1 && back.alarm_off == -1);
    CHECK(sync_time_bed_day(&back, 3, &on, &s, &e) && on && s == 1260 && e == SYNC_TIME_END_UNKNOWN);
    // Unusable: not told.
    back = read("{\"rev\":1,\"days\":[1,2,3,4,5,6,7],\"bed_days\":[null,[2000,1]],\"warn_only\":3}");
    CHECK(back.set && back.bed == -1 && back.warn_only == -1);
    CHECK(!sync_time_bed_day(&back, 0, &on, &s, &e));

    // Compared day by day; a setting one of the two does not tell is not.
    SyncTime a = week(1), b;
    sync_time_set_bed_days(&a, 0x7E, start, end);
    b = a;
    CHECK(sync_time_same(&a, &b));
    b.bed_day_start[2] = 1200;
    CHECK(!sync_time_same(&a, &b));
    b = a;
    a.warn_only = 1;
    CHECK(sync_time_same(&a, &b));
    b.warn_only = 0;
    CHECK(!sync_time_same(&a, &b));
    b.warn_only = 1;
    a.alarm_off = 0;
    b.alarm_off = 1;
    CHECK(!sync_time_same(&a, &b));

    // The stricter: day by day, the software suspended, the alarm sounding.
    a = week(1);
    sync_time_set_bed_days(&a, 0x7E, start, end);
    a.warn_only = 1;
    a.alarm_off = 1;
    b = week(1);
    b.bed = 1;
    b.bed_start = 1320;
    b.bed_end = 360;
    b.warn_only = 0;
    b.alarm_off = 0;
    sync_time_stricter(&a, &b);
    CHECK(a.warn_only == 0 && a.alarm_off == 0);
    CHECK(sync_time_bed_day(&a, 0, &on, &s, &e) && on && s == 1320 && e == 360);
    CHECK(sync_time_bed_day(&a, 1, &on, &s, &e) && on && s == 1260 && e == 420);
    CHECK(sync_time_bed_day(&a, 5, &on, &s, &e) && on && s == 1320 && e == 420);
    // The pauses need the console to only warn: kept so when one says it.
    a = week(1);
    a.warn_only = 1;
    a.breaks = true;
    a.break_interval_min = 30;
    a.break_pause_min = 5;
    b = week(1);
    b.warn_only = 0;
    sync_time_stricter(&a, &b);
    CHECK(a.warn_only == 1);

    // Filled from what the console holds.
    a = week(4);
    b = week(0);
    sync_time_set_bed_days(&b, 0x7E, start, end);
    b.warn_only = 1;
    b.alarm_off = 0;
    sync_time_fill(&a, &b);
    CHECK(a.bed == SYNC_TIME_BED_BY_DAY && a.warn_only == 1 && a.alarm_off == 0 && sync_time_same(&a, &b));

    // Told for the first time (a console updated): at the same revision.
    SyncTimeState st;
    sync_time_state_clear(&st);
    st.known = true;
    st.last = week(5);
    SyncTime local = week(0);
    local.warn_only = 1;
    local.alarm_off = 0;
    SyncTimePlan p;
    sync_time_plan(&local, &st, NULL, 0, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 5 && p.set.warn_only == 1);
    // Changed here afterwards: a new revision.
    sync_time_done(&st, &p);
    local.warn_only = 0;
    sync_time_plan(&local, &st, NULL, 0, false, &p);
    CHECK(p.act == SyncTimeAct_Tell && p.set.rev == 6);

    // The record holds them all.
    st.last = week(12);
    sync_time_set_bed_days(&st.last, 0x7E, start, end);
    st.last.week_budget_min = 10080;
    st.last.breaks = true;
    st.last.break_interval_min = 1440;
    st.last.break_pause_min = 1439;
    st.last.warn_only = st.last.alarm_off = 0;
    char rec[SYNC_TIME_STATE_MAX];
    const size_t n = sync_time_state_write(&st, rec, sizeof(rec));
    SyncTimeState again;
    sync_time_state_parse(&again, rec, n);
    CHECK(n && again.known && sync_time_same(&again.last, &st.last) && again.last.bed == SYNC_TIME_BED_BY_DAY && again.last.alarm_off == 0);
}

int main(void)
{
    test_object();
    test_same_and_stricter();
    test_record();
    test_days_and_modes();
    test_plan();
    return CHECK_DONE("time: play-time settings of the linked consoles");
}
