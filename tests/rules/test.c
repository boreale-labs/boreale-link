// sync_rules: rules.json read with its schema, the effective week never above
// the nominal one, what is written (lowered at once, raised only when the
// agent had lowered it, put back when the rules are off), and the agent's own
// record round-tripped with the keys a version does not know.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_rules.h"

#define NL SYNC_RULES_NOLIMIT
#define NO SYNC_RULES_NONE

static SyncRulesInput input(int weekday, bool spent_ok, uint32_t spent_s, const char *date, bool breaks_ok, uint64_t at_s)
{
    SyncRulesInput in;
    memset(&in, 0, sizeof(in));
    in.weekday = weekday;
    in.spent_ok = spent_ok;
    in.spent_s = spent_s;
    in.date = date;
    in.breaks_ok = breaks_ok;
    in.at_s = at_s;
    return in;
}

static SyncRules parse(const char *text)
{
    SyncRules r;
    sync_rules_parse(&r, text, strlen(text));
    return r;
}

static void test_parse(void)
{
    SyncRules r = parse("{\"schema\":1,\"active\":true,\"nominal\":[60,60,60,60,60,90,1440],\"future\":{\"a\":[1,2]}}");
    CHECK(r.valid && r.active && r.nominal[0] == 60 && r.nominal[5] == 90 && r.nominal[6] == NL);
    r = parse("{\"nominal\":[0,1,2,3,4,5,6]}");   // no schema: 1; no active: on
    CHECK(r.valid && r.active && r.nominal[0] == 0 && r.nominal[6] == 6);
    r = parse("{\"schema\":1,\"active\":false,\"nominal\":[1,1,1,1,1,1,1]}");
    CHECK(r.valid && !r.active);
    r = parse("{\"active\":false,\"nominal\":[1,1,1,1,1,1,1],\"schema\":1}");   // key order free
    CHECK(r.valid && !r.active);
}

static void test_unusable(void)
{
    CHECK(!parse("").valid);
    CHECK(!parse("not json").valid);
    CHECK(!parse("[1,2,3]").valid);
    CHECK(!parse("{\"schema\":1}").valid);                                              // no week
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,2,3]}").valid);                          // short
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,1441]}").valid);               // out of range
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,-1]}").valid);
    CHECK(!parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,\"x\"]}").valid);
    CHECK(!parse("{\"schema\":2,\"nominal\":[1,1,1,1,1,1,1]}").valid);                  // newer: as absent
    CHECK(!parse("{\"schema\":0,\"nominal\":[1,1,1,1,1,1,1]}").valid);
    CHECK(!parse("{\"schema\":\"1\",\"nominal\":[1,1,1,1,1,1,1]}").valid);
}

static void test_breaks_parse(void)
{
    SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"breaks\":{\"interval\":30,\"pause\":5}}");
    CHECK(r.valid && r.breaks.enabled && r.breaks.interval_min == 30 && r.breaks.pause_min == 5);
    r = parse("{\"breaks\":{\"pause\":10,\"x\":[1,2],\"interval\":45},\"nominal\":[1,1,1,1,1,1,1],\"schema\":1}");
    CHECK(r.valid && r.breaks.enabled && r.breaks.interval_min == 45 && r.breaks.pause_min == 10);   // key order free, unknown key skipped
    // Unusable settings are off and never spoil the week.
    const char *bad[] = {
        "{\"interval\":30}", "{\"pause\":5}", "{\"interval\":1,\"pause\":1}", "{\"interval\":241,\"pause\":5}",
        "{\"interval\":30,\"pause\":0}", "{\"interval\":30,\"pause\":61}", "{\"interval\":10,\"pause\":10}",
        "{\"interval\":\"30\",\"pause\":5}", "{\"interval\":30.5,\"pause\":5}", "[30,5]", "7",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        char text[200];
        snprintf(text, sizeof(text), "{\"schema\":1,\"nominal\":[1,1,1,1,1,1,1],\"breaks\":%s}", bad[i]);
        r = parse(text);
        CHECK(r.valid && !r.breaks.enabled);
    }
    r = parse("{\"schema\":1,\"nominal\":[1,1,1,1,1,1,1]}");
    CHECK(r.valid && !r.breaks.enabled);
    // A newer file is none of our business, breaks included.
    r = parse("{\"schema\":2,\"nominal\":[1,1,1,1,1,1,1],\"breaks\":{\"interval\":30,\"pause\":5}}");
    CHECK(!r.valid && !r.breaks.enabled);
}

static void test_effective_not_above_nominal(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,45,30,20,10,0,1440]}");
    const SyncRulesInput in = input(2, true, 600, "2026-11-30", false, 0);
    uint16_t eff[7];
    sync_rules_effective(&r, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] <= r.nominal[d]);
    CHECK(eff[0] == 60 && eff[6] == NL);
    const SyncRules none = parse("");
    sync_rules_effective(&none, &in, NULL, eff);   // no rules: nothing limited by them
    CHECK(eff[0] == NL);
}

static SyncRulesPlan plan(const SyncRules *r, const SyncRulesState *s, const uint16_t console[7], bool ok,
                          const uint16_t eff[7])
{
    SyncRulesPlan p;
    sync_rules_plan(r, s, console, ok, eff, &p);
    return p;
}

// The time shared with the linked consoles (sync_common.h) is today's ceiling:
// lowered at once, raised again when the others' count goes down (a new day,
// a console back), never above the parent's week, and extra time stays on top.
static void test_common_time(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[90,90,90,90,90,90,90]}");
    SyncRulesInput in = input(3, true, 1200, "2026-12-02", false, 0);
    uint16_t eff[7];
    in.common_ok = true;
    in.common_min = 50;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 50 && eff[2] == 90 && eff[4] == 90);   // today only
    SyncRulesState s;
    sync_rules_state_clear(&s);
    uint16_t console[7] = { 90, 90, 90, 90, 90, 90, 90 };
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == (1u << 3) && p.days[3] == 50 && !strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &r, &p);
    console[3] = 50;
    // The other console came back with less than was set aside for it: raised, since the 50 was the agent's.
    in.common_min = 65;
    sync_rules_effective(&r, &in, NULL, eff);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 65 && !strcmp(p.why, "raise"));
    // More left to the group than the parent's day: the day is the parent's.
    in.common_min = 120;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 90);
    // Nothing left: 0, and the extra time given on this console is still played.
    in.common_min = 0;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 0);
    in.extra_min = 20;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 20);
    in.extra_min = 0;
    // A day without a limit gets the group's.
    const SyncRules free_day = parse("{\"schema\":1,\"nominal\":[60,60,60,1440,60,60,60]}");
    in.common_min = 70;
    sync_rules_effective(&free_day, &in, NULL, eff);
    CHECK(eff[3] == 70);
    // Not known (no group, or nothing heard yet), the rules off, or the weekday not known: the week as it is.
    in.common_ok = false;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 90);
    in.common_ok = true;
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[90,90,90,90,90,90,90]}");
    sync_rules_effective(&off, &in, NULL, eff);
    CHECK(eff[3] == 90);
    in.weekday = -1;
    sync_rules_effective(&r, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 90);
    // With a weekly budget, the lower of the two holds.
    const SyncRules both = parse("{\"schema\":1,\"nominal\":[90,90,90,90,90,90,90],\"week_budget_min\":40}");
    in = input(3, true, 600, "2026-12-02", false, 0);
    sync_rules_effective(&both, &in, NULL, eff);
    const uint16_t by_week = eff[3];
    in.common_ok = true;
    in.common_min = 25;
    sync_rules_effective(&both, &in, NULL, eff);
    CHECK(by_week > 25 ? eff[3] == 25 : eff[3] == by_week);
    in.common_min = 80;
    sync_rules_effective(&both, &in, NULL, eff);
    CHECK(eff[3] == by_week);
}

// Extra time given today stays on top of the rules: the next reading must not
// take it back (weekday 3 = Wednesday, the limit 60 raised to 90).
// The group's extra time: today is lifted above the parent's week as far as
// the group's ceiling allows, written even though the day was not the
// agent's, and put back when it is over.
static void test_common_extra_time(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[90,90,90,90,90,90,90]}");
    SyncRulesInput in = input(3, true, 5400, "2026-12-02", false, 0);
    uint16_t eff[7], base[7];
    SyncRulesState s;
    sync_rules_state_clear(&s);
    uint16_t console[7] = { 90, 90, 90, 90, 90, 90, 90 };
    // 120 shared plus 30, nothing played elsewhere: the ceiling is 150, the day 90 + 30.
    in.common_ok = true;
    in.common_min = 150;
    sync_rules_effective(&r, &in, NULL, base);
    in.common_extra_min = 30;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(base[3] == 90 && eff[3] == 120 && eff[2] == 90 && eff[4] == 90);   // today only
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(!p.write);   // not a day the agent wrote: the plain plan leaves it
    sync_rules_plan_common_extra(&r, console, true, 3, base, eff, &p);
    CHECK(p.write && p.mask == (1u << 3) && p.days[3] == 120 && strstr(p.why, "extra time"));
    sync_rules_wrote(&s, &r, &p);
    console[3] = 120;
    CHECK(s.written[3] == 120);
    // Nothing more to write; a console's own extra time still comes on top.
    p = plan(&r, &s, console, true, eff);
    sync_rules_plan_common_extra(&r, console, true, 3, base, eff, &p);
    CHECK(!p.write);
    in.extra_min = 15;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 135);
    in.extra_min = 0;
    // The other console plays the extra time: the ceiling comes down, and this console with it.
    in.common_min = 100;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 100);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 100 && !strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &r, &p);
    console[3] = 100;
    // More extra time for the group: raised, the day is the agent's now.
    in.common_min = 130;
    in.common_extra_min = 60;
    sync_rules_effective(&r, &in, NULL, eff);
    p = plan(&r, &s, console, true, eff);
    CHECK(eff[3] == 130 && p.write && p.days[3] == 130 && !strcmp(p.why, "raise"));
    sync_rules_wrote(&s, &r, &p);
    console[3] = 130;
    // The next day: yesterday's limit goes back to the parent's week, and is the parent's again.
    in = input(4, true, 0, "2026-12-03", false, 0);
    in.common_ok = true;
    in.common_min = 120;
    sync_rules_effective(&r, &in, NULL, eff);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == (1u << 3) && p.days[3] == 90 && !strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &r, &p);
    CHECK(s.written[3] == NO);

    // A limit someone else set (not where the rules keep it) is never lifted.
    sync_rules_state_clear(&s);
    const uint16_t other[7] = { 90, 90, 90, 45, 90, 90, 90 };
    in = input(3, true, 0, "2026-12-02", false, 0);
    in.common_ok = true;
    in.common_min = 150;
    sync_rules_effective(&r, &in, NULL, base);
    in.common_extra_min = 30;
    sync_rules_effective(&r, &in, NULL, eff);
    p = plan(&r, &s, other, true, eff);
    sync_rules_plan_common_extra(&r, other, true, 3, base, eff, &p);
    CHECK(!p.write);
    // Nor a console that was not read, a day that is not known, rules that are off or not there.
    p = plan(&r, &s, console, false, eff);
    sync_rules_plan_common_extra(&r, console, false, 3, base, eff, &p);
    CHECK(!p.write);
    const uint16_t at_nominal[7] = { 90, 90, 90, 90, 90, 90, 90 };
    memset(&p, 0, sizeof(p));
    sync_rules_plan_common_extra(&r, at_nominal, true, -1, base, eff, &p);
    sync_rules_plan_common_extra(&r, at_nominal, true, 7, base, eff, &p);
    CHECK(!p.write);
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[90,90,90,90,90,90,90]}");
    sync_rules_effective(&off, &in, NULL, eff);
    CHECK(eff[3] == 90);   // rules off: no common time, no extra time of the group's
    sync_rules_plan_common_extra(&off, at_nominal, true, 3, base, eff, &p);
    SyncRules bad;
    sync_rules_clear(&bad);
    sync_rules_plan_common_extra(&bad, at_nominal, true, 3, base, eff, &p);
    CHECK(!p.write);
    // The console lock is not lifted by it.
    const uint16_t locked[7] = { 0, 0, 0, 0, 0, 0, 0 };
    sync_rules_effective(&r, &in, NULL, eff);
    p = plan(&r, &s, locked, true, eff);
    sync_rules_plan_common_extra(&r, locked, true, 3, base, eff, &p);
    sync_rules_plan_locked(&p, locked);
    CHECK(!p.write);
    // A day without a limit stays without one; the ceiling alone holds it.
    const SyncRules free_day = parse("{\"schema\":1,\"nominal\":[90,90,90,1440,90,90,90]}");
    sync_rules_effective(&free_day, &in, NULL, eff);
    CHECK(eff[3] == 150);
    // Never as far as "no limit".
    in.common_min = 1440;
    in.common_extra_min = 1440;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == SYNC_RULES_WIRE_NOLIMIT - 1);

    // The rules turned off while the agent's limit is above the parent's week: put back.
    sync_rules_state_clear(&s);
    s.written[3] = 120;
    const uint16_t raised[7] = { 90, 90, 90, 120, 90, 150, 90 };   // Friday above: the parent's own
    in = input(3, false, 0, "", false, 0);
    sync_rules_effective(&off, &in, NULL, eff);
    p = plan(&off, &s, raised, true, eff);
    CHECK(p.write && p.mask == (1u << 3) && p.days[3] == 90);
    sync_rules_wrote(&s, &off, &p);
    CHECK(s.written[3] == NO);
}

static void test_extra_time_kept(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":300}");
    SyncRulesInput in = input(3, true, 1200, "2026-12-02", false, 0);
    in.extra_min = 30;
    uint16_t eff[7];
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 90 && eff[2] == 60 && eff[4] == 60);   // today only
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t console[7] = { 60, 60, 60, 90, 60, 60, 60 };
    CHECK(!plan(&r, &s, console, true, eff).write);   // the 90 stays
    in.extra_min = 0;   // no extra time: the 90 is lowered back, as before
    sync_rules_effective(&r, &in, NULL, eff);
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 60);
    // No limit that day: nothing to add to.
    const SyncRules free_day = parse("{\"schema\":1,\"nominal\":[60,60,60,1440,60,60,60]}");
    in.extra_min = 30;
    sync_rules_effective(&free_day, &in, NULL, eff);
    CHECK(eff[3] == NL);
    // An exhausted weekly budget: the extra time is what is left of today.
    const SyncRules spent = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":60}");
    in = input(3, true, 0, "2026-12-02", false, 0);
    in.extra_min = 15;
    sync_rules_effective(&spent, &in, NULL, eff);
    CHECK(eff[3] <= 75);
}

static void test_plan_lowers_at_once(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t eff[7] = { 60, 60, 20, 60, 60, 60, 60 };
    const uint16_t console[7] = { 60, 60, 60, 60, 60, 90, NL };   // Saturday and Sunday above
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 2) | (1u << 5) | (1u << 6)));
    CHECK(p.days[2] == 20 && p.days[5] == 60 && p.days[6] == 60 && !strcmp(p.why, "lower"));
    // nothing to do: the same
    const uint16_t same[7] = { 60, 60, 20, 60, 60, 60, 60 };
    p = plan(&r, &s, same, true, eff);
    CHECK(!p.write && p.mask == 0);
}

static void test_plan_raises_only_what_it_lowered(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t low[7] = { 60, 60, 20, 60, 60, 60, 60 };
    SyncRulesPlan p = plan(&r, &s, low, true, low);
    CHECK(!p.write);
    // The rule relaxes: Tuesday may go back up to 40, but the agent never wrote it.
    const uint16_t eff[7] = { 60, 60, 40, 60, 60, 60, 60 };
    p = plan(&r, &s, low, true, eff);
    CHECK(!p.write);   // a limit someone set is left alone
    // Now it is the agent's own (it wrote 20).
    s.written[2] = 20;
    p = plan(&r, &s, low, true, eff);
    CHECK(p.write && p.mask == (1u << 2) && p.days[2] == 40 && !strcmp(p.why, "raise"));
    // Someone changed it since: no longer ours.
    const uint16_t other[7] = { 60, 60, 25, 60, 60, 60, 60 };
    p = plan(&r, &s, other, true, eff);
    CHECK(!p.write);
}

static void test_plan_off_restores_nominal(void)
{
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    s.written[1] = 10;
    s.written[3] = 30;
    const uint16_t console[7] = { 60, 10, 15, 30, 60, 90, 60 };   // Tuesday: someone's; Friday above: the parent's
    uint16_t eff[7];
    const SyncRulesInput in = input(1, false, 0, "", false, 0);
    sync_rules_effective(&off, &in, NULL, eff);
    SyncRulesPlan p = plan(&off, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 1) | (1u << 3)) && p.days[1] == 60 && p.days[3] == 60);
    CHECK(!strcmp(p.why, "restore"));
    sync_rules_wrote(&s, &off, &p);
    CHECK(s.written[1] == NO && s.written[3] == NO);   // the parent's again
}

// Extra time given today, then the rules turned off while a pause holds the
// day: it comes back with its extra time, and is the parent's.
static void test_plan_off_keeps_extra_time(void)
{
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    s.written[1] = 40;
    const uint16_t console[7] = { 60, 40, 60, 60, 60, 60, 60 };
    uint16_t eff[7];
    SyncRulesInput in = input(1, true, 1800, "2026-11-30", true, 1000);
    in.extra_min = 30;
    sync_rules_effective(&off, &in, NULL, eff);
    const SyncRulesPlan p = plan(&off, &s, console, true, eff);
    CHECK(p.mask == (1u << 1) && p.days[1] == 90);
    sync_rules_wrote(&s, &off, &p);
    CHECK(s.written[1] == NO);
}

static void test_plan_safe_cases(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    const uint16_t eff[7] = { 10, 10, 10, 10, 10, 10, 10 };
    const uint16_t console[7] = { 60, 60, 60, 60, 60, 60, 60 };
    CHECK(!plan(&r, &s, console, false, eff).write);                 // the console was not read
    const SyncRules none = parse("{\"schema\":2,\"nominal\":[1,1,1,1,1,1,1]}");
    CHECK(!plan(&none, &s, console, true, eff).write);               // no rules: untouched
    // No limit on the console and a limit by the rules: lowered.
    const uint16_t open[7] = { NL, NL, NL, NL, NL, NL, NL };
    const SyncRulesPlan p = plan(&r, &s, open, true, eff);
    CHECK(p.write && p.mask == 0x7F && p.days[0] == 10);
}

static void test_wrote_keeps_what_it_lowered(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    SyncRulesPlan p;
    memset(&p, 0, sizeof(p));
    p.write = true;
    p.mask = (1u << 2) | (1u << 4);
    p.days[2] = 20;
    p.days[4] = 60;   // back at the nominal limit
    sync_rules_wrote(&s, &r, &p);
    CHECK(s.written[2] == 20 && s.written[4] == NO && s.written[0] == NO);
}

// The pauses through the effective week: today's limit is the end of the
// block, only today's, never above the nominal one.
static void test_breaks_effective(void)
{
    const SyncRules r =
        parse("{\"schema\":1,\"nominal\":[120,120,120,120,120,120,1440],\"breaks\":{\"interval\":30,\"pause\":5}}");
    SyncBreaksState st;
    sync_breaks_reset(&st);
    SyncRulesInput in = input(2, true, 600, "2026-11-30", true, 1000);
    uint16_t eff[7];
    sync_rules_effective(&r, &in, &st, eff);
    CHECK(eff[2] == 40 && eff[0] == 120 && eff[1] == 120 && eff[3] == 120 && eff[6] == NL);   // 10 min played + 30
    // Played on, still in the block.
    in.spent_s = 1200;
    in.at_s = 1600;
    sync_rules_effective(&r, &in, &st, eff);
    CHECK(eff[2] == 40);
    // Past the alarm (2400 s): the next one is 30 min on.
    in.spent_s = 2500;
    in.at_s = 2900;
    sync_rules_effective(&r, &in, &st, eff);
    CHECK(eff[2] == 72 && st.last_event == SyncBreaksEvent_Continued);   // ceil((2500 + 1800) / 60)
    // Sunday: no limit at all, the pauses still apply.
    sync_breaks_reset(&st);
    in.weekday = 6;
    in.spent_s = 0;
    sync_rules_effective(&r, &in, &st, eff);
    CHECK(eff[6] == 30 && eff[2] == 120);
}

static void test_breaks_off_cases(void)
{
    const SyncRules on =
        parse("{\"schema\":1,\"nominal\":[120,120,120,120,120,120,120],\"breaks\":{\"interval\":30,\"pause\":5}}");
    SyncBreaksState st;
    uint16_t eff[7];
    const SyncRulesInput ok = input(1, true, 600, "2026-11-30", true, 1000);
    SyncRulesInput in = ok;
    // Each of these puts the nominal week back, and forgets the block.
    in.breaks_ok = false;   // suspend mode or alarm off
    sync_rules_effective(&on, &in, &st, eff);
    CHECK(eff[1] == 120 && !st.started);
    in = ok;
    in.spent_ok = false;
    sync_rules_effective(&on, &in, &st, eff);
    CHECK(eff[1] == 120 && !st.started);
    in = ok;
    in.at_s = 0;   // no user clock
    sync_rules_effective(&on, &in, &st, eff);
    CHECK(eff[1] == 120 && !st.started);
    in = ok;
    in.weekday = -1;
    sync_rules_effective(&on, &in, &st, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 120);
    const SyncRules inactive = parse(
        "{\"schema\":1,\"active\":false,\"nominal\":[120,120,120,120,120,120,120],\"breaks\":{\"interval\":30,\"pause\":5}}");
    sync_rules_effective(&inactive, &ok, &st, eff);
    CHECK(eff[1] == 120 && !st.started);
    const SyncRules none = parse("{\"schema\":1,\"nominal\":[120,120,120,120,120,120,120]}");
    sync_rules_effective(&none, &ok, &st, eff);
    CHECK(eff[1] == 120 && !st.started);
    sync_rules_effective(&on, &ok, NULL, eff);   // no memory given: no pauses
    CHECK(eff[1] == 120);
    // The block's end reaches the day's limit: the rule is gone, the limit is the nominal one.
    const SyncRules shortday =
        parse("{\"schema\":1,\"nominal\":[20,20,20,20,20,20,20],\"breaks\":{\"interval\":30,\"pause\":5}}");
    sync_breaks_reset(&st);
    sync_rules_effective(&shortday, &ok, &st, eff);
    CHECK(eff[1] == 20);
}

// What the agent writes: the alarm lowers today's limit (the day is then the
// agent's own), raises it at the next block, and puts the nominal one back
// when the pauses cannot apply any more.
static void test_breaks_plan(void)
{
    const SyncRules on =
        parse("{\"schema\":1,\"nominal\":[120,120,120,120,120,120,120],\"breaks\":{\"interval\":30,\"pause\":5}}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    SyncBreaksState st;
    sync_breaks_reset(&st);
    SyncRulesInput in = input(3, true, 0, "2026-11-30", true, 10000);
    uint16_t eff[7], console[7] = { 120, 120, 120, 120, 120, 120, 120 };
    sync_rules_effective(&on, &in, &st, eff);
    SyncRulesPlan p = plan(&on, &s, console, true, eff);
    CHECK(p.write && p.mask == (1u << 3) && p.days[3] == 30 && !strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &on, &p);
    console[3] = 30;
    CHECK(s.written[3] == 30);
    // A pause (no play for 6 minutes), then play: the block restarts from the new time.
    in.spent_s = 1700;
    in.at_s = 11000;
    sync_rules_effective(&on, &in, &st, eff);   // still in the block (alarm 1800)
    in.at_s = 11400;
    sync_rules_effective(&on, &in, &st, eff);   // idle 400 s >= 300: paused
    CHECK(st.last_event == SyncBreaksEvent_Paused && eff[3] == 59);   // 1700 + 1800 = 3500 s, rounded up to 59 min
    p = plan(&on, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 59 && !strcmp(p.why, "raise"));   // ours: raised
    sync_rules_wrote(&s, &on, &p);
    console[3] = 59;
    // A limit someone else set is left alone.
    console[3] = 45;
    p = plan(&on, &s, console, true, eff);
    CHECK(!p.write);
    // The console turns to suspend mode: the nominal week is back, the day is the parent's again.
    console[3] = 59;
    in.breaks_ok = false;
    sync_rules_effective(&on, &in, &st, eff);
    p = plan(&on, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 120);
    sync_rules_wrote(&s, &on, &p);
    CHECK(s.written[3] == NO);
}

static void test_state_round_trip(void)
{
    const char *text = "schema=1\nwritten=60,60,20,65535,60,60,60\nfuture=x\n";
    SyncRulesState s;
    sync_rules_state_parse(&s, text, strlen(text));
    CHECK(s.written[2] == 20 && s.written[3] == NL);
    char out[256];
    const size_t n = sync_rules_state_write(&s, out, sizeof(out));
    CHECK(n && strstr(out, "written=60,60,20,65535,60,60,60\n") && strstr(out, "future=x\n"));
    char small[10];
    CHECK(sync_rules_state_write(&s, small, sizeof(small)) == 0);

    SyncRulesState again;
    sync_rules_state_parse(&again, out, n);
    CHECK(again.written[2] == 20);

    // A fresh agent owns nothing.
    sync_rules_state_parse(&s, "", 0);
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);
    // Short or garbled: nothing is ours.
    sync_rules_state_parse(&s, "schema=1\nwritten=1,2,3\n", 22);
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);
    sync_rules_state_parse(&s, "written=1,2,x,4,5,6,7\n", 22);
    CHECK(s.written[0] == NO);
}

static void test_state_newer_schema(void)
{
    const char *text = "schema=9\nwritten=1,2,3,4,5,6,7\n";
    SyncRulesState s;
    sync_rules_state_parse(&s, text, strlen(text));
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);   // not ours to act on
    char out[64];
    CHECK(!sync_rules_state_may_write(&s) && sync_rules_state_write(&s, out, sizeof(out)) == 0);   // never written over
}

static void test_budget_keys(void)
{
    SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":300,\"week_first_day\":0,\"x\":1}");
    CHECK(r.valid && r.week_budget_min == 300 && r.week_first_day == 0);
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");   // PlayGuard writes none without a budget
    CHECK(r.valid && r.week_budget_min == 0 && r.week_first_day == 1);
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":99999,\"week_first_day\":7}");
    CHECK(r.week_budget_min == SYNC_WEEK_BUDGET_MAX && r.week_first_day == 1);   // clamped; not a day: Monday
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":\"300\",\"week_first_day\":\"0\"}");
    CHECK(r.valid && r.week_budget_min == 0 && r.week_first_day == 1);   // wrong type: skipped
    r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":-5}");
    CHECK(r.valid && r.week_budget_min == 0);
}

static void ledger_of(SyncWeekLedger *l, const char *text)
{
    sync_week_ledger_parse(l, text, strlen(text));
}

// The agent's days, minute by minute where it matters: the budget acts through
// the same plan as every rule, writes once in the morning, and puts the week
// back when it is switched off or a new week begins.
static void test_budget_through_the_plan(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    SyncWeekLedger l;
    ledger_of(&l, "");
    uint16_t console[7] = { 60, 60, 60, 60, 60, 60, 60 };
    uint16_t eff[7];
    SyncRulesInput in = input(1, true, 0, "2026-11-30", false, 0);   // Monday morning
    in.ledger = &l;
    in.console = console;
    sync_rules_effective(&r, &in, NULL, eff);
    SyncRulesPlan p = plan(&r, &s, console, true, eff);
    CHECK(!p.write);   // 150 min cover Monday at 60: nothing to lower yet

    // Monday and Tuesday played: Wednesday has 30 min, Thursday on too.
    ledger_of(&l, "2026-11-30=3600\n");
    in.date = "2026-12-01";
    in.spent_s = 3600;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[2] == 60 && eff[3] == 30 && eff[0] == 30);   // Tuesday: 60; to come: 150 - 120
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.mask == ((1u << 3) | (1u << 4) | (1u << 5) | (1u << 6) | (1u << 0)) && p.days[3] == 30);
    CHECK(!strcmp(p.why, "lower"));
    sync_rules_wrote(&s, &r, &p);
    CHECK(s.written[3] == 30 && s.written[2] == NO);
    for (int d = 0; d < 7; d++)
        if (p.mask & (1u << d)) console[d] = p.days[d];

    // Same minute again: nothing more to write.
    in.console = console;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(!plan(&r, &s, console, true, eff).write);

    // Wednesday: 20 min played of the 30; Thursday on is 10 min. A fall of 20 min is a step.
    ledger_of(&l, "2026-11-30=3600\n2026-12-01=3600\n");
    in.date = "2026-12-02";
    in.spent_s = 1200;
    sync_rules_effective(&r, &in, NULL, eff);
    CHECK(eff[3] == 30 && eff[4] == 10);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[4] == 10 && !(p.mask & (1u << 3)));

    // The budget is taken off the file: what the agent lowered goes back.
    const SyncRules none = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    in.date = "2026-12-02";
    sync_rules_effective(&none, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&none, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 60 && !strcmp(p.why, "raise"));

    // The rules are off (active:false): the budget stands aside too.
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    sync_rules_effective(&off, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&off, &s, console, true, eff);
    CHECK(p.write && !strcmp(p.why, "restore"));

    // A new week: the next Monday, the days the agent lowered come back (min(N, B)).
    in.date = "2026-12-07";
    in.spent_ok = false;
    sync_rules_effective(&r, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    p = plan(&r, &s, console, true, eff);
    CHECK(p.write && p.days[3] == 60 && !strcmp(p.why, "raise"));
}

static void test_budget_without_date_or_clock(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncWeekLedger l;
    ledger_of(&l, "");
    uint16_t eff[7];
    SyncRulesInput in = input(-1, false, 0, "", false, 0);   // the clock is not known, nothing seen: the nominal week
    in.ledger = &l;
    sync_rules_effective(&r, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] == 60);
    // The effective week is never above the nominal one, whatever is given.
    in.date = "2026-12-02";
    in.spent_ok = true;
    in.spent_s = 99999;
    sync_rules_effective(&r, &in, NULL, eff);
    for (int d = 0; d < 7; d++) CHECK(eff[d] <= r.nominal[d]);
}

// The same file with its `breaks` set: every other key kept, a newer version's too.
static void test_set_breaks(void)
{
    static const char FILE_[] = "{\"schema\":1,\"active\":true,\"nominal\":[60,60,60,60,60,60,1440],\"future\":{\"a\":[1,2]}}";
    char out[SYNC_RULES_FILE_MAX];
    size_t n = 0;
    SyncBreaks b = { true, 30, 5 };
    // Added at the end.
    CHECK(sync_rules_set_breaks(FILE_, sizeof(FILE_) - 1, &b, out, sizeof(out), &n));
    SyncRules r;
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && r.active && r.nominal[0] == 60 && r.nominal[6] == SYNC_RULES_NOLIMIT);
    CHECK(r.breaks.enabled && r.breaks.interval_min == 30 && r.breaks.pause_min == 5);
    CHECK(strstr(out, "\"future\":{\"a\":[1,2]}") != NULL);
    // Replaced in the middle, then removed from every place.
    char again[SYNC_RULES_FILE_MAX];
    size_t m = 0;
    b = (SyncBreaks){ true, 45, 10 };
    CHECK(sync_rules_set_breaks(out, n, &b, again, sizeof(again), &m));
    sync_rules_parse(&r, again, m);
    CHECK(r.breaks.enabled && r.breaks.interval_min == 45 && r.breaks.pause_min == 10);
    CHECK(strstr(again, "\"future\"") != NULL);
    char gone[SYNC_RULES_FILE_MAX];
    size_t g = 0;
    CHECK(sync_rules_set_breaks(again, m, NULL, gone, sizeof(gone), &g));
    sync_rules_parse(&r, gone, g);
    CHECK(r.valid && !r.breaks.enabled && strstr(gone, "breaks") == NULL && strstr(gone, "\"future\"") != NULL);
    // Off when there was nothing: unchanged in content.
    CHECK(sync_rules_set_breaks(FILE_, sizeof(FILE_) - 1, NULL, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && !r.breaks.enabled && r.nominal[1] == 60);
    // The first and the last member, whichever the order.
    static const char FIRST[] = "{\"breaks\":{\"interval\":30,\"pause\":5},\"schema\":1,\"nominal\":[1,2,3,4,5,6,7]}";
    CHECK(sync_rules_set_breaks(FIRST, sizeof(FIRST) - 1, NULL, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && !r.breaks.enabled && r.nominal[6] == 7);
    b = (SyncBreaks){ true, 60, 15 };
    CHECK(sync_rules_set_breaks(FIRST, sizeof(FIRST) - 1, &b, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.breaks.interval_min == 60 && r.breaks.pause_min == 15 && r.nominal[0] == 1);
    // Not valid breaks are not written; an unreadable or newer file is never rewritten; a small buffer gives nothing.
    b = (SyncBreaks){ true, 10, 10 };
    CHECK(sync_rules_set_breaks(FILE_, sizeof(FILE_) - 1, &b, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(!r.breaks.enabled);
    b = (SyncBreaks){ true, 30, 5 };
    static const char NEWER[] = "{\"schema\":2,\"nominal\":[60,60,60,60,60,60,60]}";
    CHECK(!sync_rules_set_breaks(NEWER, sizeof(NEWER) - 1, &b, out, sizeof(out), &n));
    CHECK(!sync_rules_set_breaks("{\"schema\":1,", 13, &b, out, sizeof(out), &n));
    CHECK(!sync_rules_set_breaks("", 0, &b, out, sizeof(out), &n));
    CHECK(!sync_rules_set_breaks(FILE_, sizeof(FILE_) - 1, &b, out, 40, &n));
}

// The same file with the first day of its week set: every other key kept.
static void test_set_week_first_day(void)
{
    static const char FILE_[] = "{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":300,\"week_first_day\":0,\"future\":[1]}";
    static const char BARE[] = "{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}";
    char out[SYNC_RULES_FILE_MAX];
    size_t n = 0;
    SyncRules r;
    CHECK(sync_rules_set_week_first_day(FILE_, sizeof(FILE_) - 1, 1, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && r.week_first_day == 1 && r.week_budget_min == 300 && r.nominal[3] == 60);
    CHECK(strstr(out, "\"future\":[1]") != NULL && strstr(out, "\"week_first_day\":0") == NULL);
    // A file that had none gets it.
    CHECK(sync_rules_set_week_first_day(BARE, sizeof(BARE) - 1, 6, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && r.week_first_day == 6 && r.nominal[0] == 60);
    // Not a day, not a document, no room: nothing written.
    CHECK(!sync_rules_set_week_first_day(FILE_, sizeof(FILE_) - 1, 7, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week_first_day(FILE_, sizeof(FILE_) - 1, -1, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week_first_day("", 0, 1, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week_first_day(FILE_, sizeof(FILE_) - 1, 1, out, 40, &n));
}

// The same file with its weekly budget set, or taken off: every other key kept.
static void test_set_week_budget(void)
{
    static const char FILE_[] = "{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_first_day\":0,\"breaks\":{\"interval\":30,\"pause\":5},\"future\":[1]}";
    char out[SYNC_RULES_FILE_MAX], again[SYNC_RULES_FILE_MAX];
    size_t n = 0, m = 0;
    SyncRules r;
    CHECK(sync_rules_set_week_budget(FILE_, sizeof(FILE_) - 1, 300, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && r.week_budget_min == 300 && r.week_first_day == 0 && r.breaks.enabled && r.nominal[3] == 60);
    CHECK(strstr(out, "\"future\":[1]") != NULL);
    // Replaced, then removed.
    CHECK(sync_rules_set_week_budget(out, n, 420, again, sizeof(again), &m));
    sync_rules_parse(&r, again, m);
    CHECK(r.week_budget_min == 420 && strstr(again, "\"week_budget_min\":300") == NULL);
    CHECK(sync_rules_set_week_budget(again, m, 0, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.valid && r.week_budget_min == 0 && strstr(out, "week_budget_min") == NULL && r.breaks.enabled);
    // The most, and above it.
    CHECK(sync_rules_set_week_budget(FILE_, sizeof(FILE_) - 1, SYNC_WEEK_BUDGET_MAX, out, sizeof(out), &n));
    sync_rules_parse(&r, out, n);
    CHECK(r.week_budget_min == SYNC_WEEK_BUDGET_MAX);
    CHECK(!sync_rules_set_week_budget(FILE_, sizeof(FILE_) - 1, SYNC_WEEK_BUDGET_MAX + 1, out, sizeof(out), &n));
    // The pauses do not touch the budget, and the budget not the pauses.
    CHECK(sync_rules_set_week_budget(FILE_, sizeof(FILE_) - 1, 300, out, sizeof(out), &n));
    SyncBreaks b = { true, 45, 10 };
    CHECK(sync_rules_set_breaks(out, n, &b, again, sizeof(again), &m));
    sync_rules_parse(&r, again, m);
    CHECK(r.week_budget_min == 300 && r.breaks.interval_min == 45);
    // An unreadable or newer file is never rewritten; a small buffer gives nothing.
    static const char NEWER[] = "{\"schema\":2,\"nominal\":[60,60,60,60,60,60,60]}";
    CHECK(!sync_rules_set_week_budget(NEWER, sizeof(NEWER) - 1, 300, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week_budget("", 0, 300, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week_budget(FILE_, sizeof(FILE_) - 1, 300, out, 40, &n));
}

// A limit given while the rules are on (an order from Home Assistant): the week
// the parent set takes it, so the next reading leaves it, and a day the rules
// hold below it comes back up when they allow it.
static void test_order_kept_by_the_rules(void)
{
    static const char FILE_[] = "{\"schema\":1,\"active\":true,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":90,\"later\":[1,{\"a\":2}]}";
    SyncRules r = parse(FILE_);
    uint16_t given[7] = { 60, 120, 1440, NL, 60, 60, 60 };
    sync_rules_take_days(&r, given, 0x0E);
    CHECK(r.nominal[0] == 60 && r.nominal[1] == 120 && r.nominal[2] == NL && r.nominal[3] == NL && r.nominal[4] == 60);
    char out[SYNC_RULES_FILE_MAX];
    size_t n = 0;
    CHECK(sync_rules_set_week(FILE_, sizeof(FILE_) - 1, r.nominal, true, out, sizeof(out), &n) && n == strlen(out));
    CHECK(strstr(out, "\"nominal\":[60,120,1440,1440,60,60,60]") && strstr(out, "\"later\":[1,{\"a\":2}]"));
    SyncRules back;
    sync_rules_parse(&back, out, n);
    CHECK(back.valid && back.active && back.week_budget_min == 90 && !memcmp(back.nominal, r.nominal, sizeof(r.nominal)));
    // Without the days, the reading lowers the 120 back to 60: what the order lost.
    const SyncRulesInput in = input(1, true, 0, "2026-11-30", false, 0);   // Monday
    uint16_t eff[7];
    SyncRulesState s;
    sync_rules_state_clear(&s);
    uint16_t console[7] = { 60, 120, 60, 60, 60, 60, 60 };
    const SyncRules old = parse(FILE_);
    sync_rules_effective(&old, &in, NULL, eff);
    CHECK(plan(&old, &s, console, true, eff).days[1] == 60);
    // With them, the budget's 90 minutes are what is held, and nothing is left to write.
    sync_rules_effective(&back, &in, NULL, eff);
    CHECK(eff[1] == 90);
    memcpy(console, eff, sizeof(console));
    sync_rules_held(&s, &back, eff, 0x0E);
    CHECK(s.written[1] == 90 && s.written[2] == 90 && s.written[0] == NO);
    CHECK(!plan(&back, &s, console, true, eff).write);
    // A day held below the parent's week is the rules'; any other limit is not.
    CHECK(sync_rules_holds(&back, &s, 1, 90) && !sync_rules_holds(&back, &s, 1, 60) && !sync_rules_holds(&back, &s, 0, 90));
    CHECK(!sync_rules_holds(&back, &s, -1, 90) && !sync_rules_holds(&back, &s, 0, NO));
    // The budget goes up: the day comes back to what the order gave.
    back.week_budget_min = 3000;
    sync_rules_effective(&back, &in, NULL, eff);
    const SyncRulesPlan p = plan(&back, &s, console, true, eff);
    CHECK((p.mask & 2) && p.days[1] == 120);
    // Given lower: the parent's own, whatever the agent had written there before.
    given[1] = 90;
    sync_rules_take_days(&back, given, 0x02);
    sync_rules_held(&s, &back, given, 0x02);
    CHECK(back.nominal[1] == 90 && s.written[1] == NO && s.written[2] == 90);
    // Rules off: the days are the parent's.
    back.active = false;
    sync_rules_held(&s, &back, console, 0x7F);
    for (int d = 0; d < 7; d++) CHECK(s.written[d] == NO);
    // Turned off and on in the file; an unreadable or newer one, or a small buffer, gives nothing.
    CHECK(sync_rules_set_week(FILE_, sizeof(FILE_) - 1, r.nominal, false, out, sizeof(out), &n));
    sync_rules_parse(&back, out, n);
    CHECK(back.valid && !back.active);
    static const char NEWER[] = "{\"schema\":2,\"nominal\":[60,60,60,60,60,60,60]}";
    CHECK(!sync_rules_set_week(NEWER, sizeof(NEWER) - 1, r.nominal, true, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week("", 0, r.nominal, true, out, sizeof(out), &n));
    CHECK(!sync_rules_set_week(FILE_, sizeof(FILE_) - 1, r.nominal, true, out, 60, &n));
}

// Just after midnight the console may still tell yesterday's play time: more
// than the day has lasted, it is not counted for the new one.
static void test_spent_of_yesterday(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncWeekLedger l;
    ledger_of(&l, "2026-11-30=3600\n");
    SyncRulesInput in = input(2, true, 3600, "2026-12-01", false, 0);
    in.ledger = &l;
    in.day_s = 20;
    SyncWeekPlan p;
    CHECK(sync_rules_spent_of_yesterday(&in) && sync_rules_week(&r, &in, &p) && p.left_min == 90);
    in.spent_s = 10;
    CHECK(!sync_rules_spent_of_yesterday(&in) && sync_rules_week(&r, &in, &p) && p.left_min == 89);
    in.day_s = 0;   // not known: believed
    in.spent_s = 3600;
    CHECK(!sync_rules_spent_of_yesterday(&in) && sync_rules_week(&r, &in, &p) && p.left_min == 30);
}

// The console lock's zeros on days the agent itself had brought to 0 (the
// budget spent): a new week, or a bigger budget, does not lift them.
static void test_console_lock_not_lifted(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    SyncRulesState s;
    sync_rules_state_clear(&s);
    s.written[0] = s.written[6] = 0;
    const uint16_t locked[7] = { 0 };
    SyncRulesPlan p = plan(&r, &s, locked, true, r.nominal);
    CHECK(p.write && p.mask == 0x41);   // without the lock: raised again
    sync_rules_plan_locked(&p, locked);
    CHECK(!p.write && !p.mask);
    // A limit above the rules is still lowered.
    const uint16_t above[7] = { 0, 90, 0, 0, 0, 0, 0 };
    p = plan(&r, &s, above, true, r.nominal);
    sync_rules_plan_locked(&p, above);
    CHECK(p.write && p.mask == 0x02 && p.days[1] == 60);
}

// The week the state tells: what was played and what is left, only with a budget that applies.
static void test_week_view(void)
{
    const SyncRules r = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    SyncWeekLedger l;
    ledger_of(&l, "2026-11-30=3600\n");
    SyncRulesInput in = input(2, true, 1800, "2026-12-01", false, 0);   // Tuesday, half an hour in
    in.ledger = &l;
    SyncWeekPlan p;
    CHECK(sync_rules_week(&r, &in, &p) && p.active);
    CHECK(p.played_week_s == 5400 && p.left_min == 60 && !p.exhausted);
    const SyncRules none = parse("{\"schema\":1,\"nominal\":[60,60,60,60,60,60,60]}");
    CHECK(!sync_rules_week(&none, &in, &p) && !p.active);
    const SyncRules off = parse("{\"schema\":1,\"active\":false,\"nominal\":[60,60,60,60,60,60,60],\"week_budget_min\":150}");
    CHECK(!sync_rules_week(&off, &in, &p));
    // No date and nothing seen: the week cannot be told.
    SyncWeekLedger empty;
    ledger_of(&empty, "");
    in.date = "";
    in.ledger = &empty;
    CHECK(!sync_rules_week(&r, &in, &p));
}

int main(void)
{
    test_parse();
    test_unusable();
    test_effective_not_above_nominal();
    test_common_extra_time();
    test_extra_time_kept();
    test_common_time();
    test_breaks_parse();
    test_breaks_effective();
    test_breaks_off_cases();
    test_breaks_plan();
    test_plan_lowers_at_once();
    test_plan_raises_only_what_it_lowered();
    test_plan_off_restores_nominal();
    test_plan_safe_cases();
    test_plan_off_keeps_extra_time();
    test_spent_of_yesterday();
    test_wrote_keeps_what_it_lowered();
    test_state_round_trip();
    test_state_newer_schema();
    test_budget_keys();
    test_budget_through_the_plan();
    test_budget_without_date_or_clock();
    test_set_breaks();
    test_set_week_first_day();
    test_set_week_budget();
    test_order_kept_by_the_rules();
    test_console_lock_not_lifted();
    test_week_view();
    return CHECK_DONE("rules: assertions passed");
}
