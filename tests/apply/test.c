// sync_apply: the orders for the eye-care pauses (break_interval, break_pause)
// and the weekly budget (week_budget):
// whole minutes within the bounds, the interval's 0 meaning "no pauses", both
// taken as timer writes and handed to the host, not carried out on the console.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "sync_apply.h"
#include "sync_breaks.h"

static SyncReason parse(const char *entity, const char *payload, SyncIntent *in)
{
    return sync_apply_parse(entity, payload, strlen(payload), in);
}

static void test_interval(void)
{
    SyncIntent in;
    CHECK(parse("break_interval", "30", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_BreakInterval && in.minutes == 30);
    CHECK(parse("break_interval", "0", &in) == SyncReason_None && in.minutes == 0);   // no pauses
    CHECK(parse("break_interval", "5", &in) == SyncReason_None);
    CHECK(parse("break_interval", "240", &in) == SyncReason_None);
    CHECK(parse("break_interval", "2", &in) == SyncReason_None);
    CHECK(parse("break_interval", "1", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_interval", "241", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_interval", "-5", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "30.5", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "soon", &in) == SyncReason_Invalid);
    CHECK(parse("break_interval", "", &in) == SyncReason_Invalid);
}

static void test_pause(void)
{
    SyncIntent in;
    CHECK(parse("break_pause", "5", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_BreakPause && in.minutes == 5);
    CHECK(parse("break_pause", "1", &in) == SyncReason_None);
    CHECK(parse("break_pause", "60", &in) == SyncReason_None);
    CHECK(parse("break_pause", "0", &in) == SyncReason_OutOfRange);   // a pause is at least a minute
    CHECK(parse("break_pause", "61", &in) == SyncReason_OutOfRange);
    CHECK(parse("break_pause", "x", &in) == SyncReason_Invalid);
}

static void test_week_budget(void)
{
    SyncIntent in;
    CHECK(parse("week_budget", "300", &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_WeekBudget && in.minutes == 300);
    CHECK(parse("week_budget", "0", &in) == SyncReason_None && in.minutes == 0);   // no budget
    CHECK(parse("week_budget", "10080", &in) == SyncReason_None && in.minutes == 10080);
    CHECK(parse("week_budget", "10081", &in) == SyncReason_OutOfRange);
    CHECK(parse("week_budget", "-5", &in) == SyncReason_Invalid);
    CHECK(parse("week_budget", "2.5", &in) == SyncReason_Invalid);
    CHECK(parse("week_budget", "", &in) == SyncReason_Invalid);
    CHECK(sync_intent_is_week_budget(SyncIntent_WeekBudget) && !sync_intent_is_week_budget(SyncIntent_BreakPause));
    CHECK(!sync_intent_is_breaks(SyncIntent_WeekBudget));
    CHECK(sync_intent_needs_timer_writes(SyncIntent_WeekBudget) && sync_intent_on_console(SyncIntent_WeekBudget));
    CHECK(!sync_intent_harmless(SyncIntent_WeekBudget));
}

// The orders for the group of linked consoles: the offline buffer and the
// group's extra time.
static void test_group(void)
{
    SyncIntent in;
    CHECK(parse("group_quota", "120", &in) == SyncReason_UnknownEntity);   // the day's limit is what the group shares: no order of its own
    CHECK(parse("group_offline_cap", "15", &in) == SyncReason_None && in.kind == SyncIntent_GroupOfflineCap && in.minutes == 15);
    CHECK(parse("group_offline_cap", "0", &in) == SyncReason_None && in.minutes == 0);
    CHECK(parse("group_offline_cap", "1440", &in) == SyncReason_None);
    CHECK(parse("group_offline_cap", "1441", &in) == SyncReason_OutOfRange);
    CHECK(parse("group_offline_cap", "long", &in) == SyncReason_Invalid);
    // The extra time: the bounds of a console's own, and the same three buttons.
    CHECK(parse("group_add_bonus_time", "45", &in) == SyncReason_None && in.kind == SyncIntent_GroupBonusTime && in.minutes == 45);
    CHECK(parse("group_add_bonus_time", "5", &in) == SyncReason_None && parse("group_add_bonus_time", "180", &in) == SyncReason_None);
    CHECK(parse("group_add_bonus_time", "4", &in) == SyncReason_OutOfRange && parse("group_add_bonus_time", "181", &in) == SyncReason_OutOfRange);
    CHECK(parse("group_add_bonus_time", "PRESS", &in) == SyncReason_Invalid);
    CHECK(parse("group_add_bonus_time_15", "PRESS", &in) == SyncReason_None && in.kind == SyncIntent_GroupBonusTime && in.minutes == 15);
    CHECK(parse("group_add_bonus_time_30", "PRESS", &in) == SyncReason_None && in.minutes == 30);
    CHECK(parse("group_add_bonus_time_60", "PRESS", &in) == SyncReason_None && in.minutes == 60);
    CHECK(parse("group_add_bonus_time_15", "15", &in) == SyncReason_Invalid);
    CHECK(parse("group_add_bonus_time_45", "PRESS", &in) == SyncReason_UnknownEntity);
    // Nothing links, unlinks or changes who is in the group.
    CHECK(parse("group_members", "x", &in) == SyncReason_UnknownEntity && parse("group_leave", "PRESS", &in) == SyncReason_UnknownEntity);
    CHECK(parse("group", "x", &in) == SyncReason_UnknownEntity && parse("group_reserved", "30", &in) == SyncReason_UnknownEntity);

    // They change what the play timer allows: under remote_timer_writes, never harmless, and the host's to write.
    const SyncIntentKind kinds[2] = { SyncIntent_GroupOfflineCap, SyncIntent_GroupBonusTime };
    for (int i = 0; i < 2; i++) {
        CHECK(sync_intent_is_group(kinds[i]) && sync_intent_needs_timer_writes(kinds[i]) && sync_intent_on_console(kinds[i]));
        CHECK(!sync_intent_harmless(kinds[i]) && !sync_intent_is_breaks(kinds[i]) && !sync_intent_is_week_budget(kinds[i]));
    }
    CHECK(!sync_intent_is_group(SyncIntent_BonusTime) && !sync_intent_is_group(SyncIntent_WeekBudget) && !sync_intent_is_group(SyncIntent_None));
    // The settings stay retained without a delay; the extra time adds up, so a late one is not carried out.
    CHECK(!sync_intent_is_one_shot(SyncIntent_GroupOfflineCap));
    CHECK(sync_intent_is_one_shot(SyncIntent_GroupBonusTime));
    CHECK(!strcmp(sync_reason_name(SyncReason_NoGroup), "no_group") && !strcmp(sync_reason_name(SyncReason_NoCommonLimit), "no_common_limit"));
}

static void test_kinds(void)
{
    CHECK(sync_intent_is_breaks(SyncIntent_BreakInterval) && sync_intent_is_breaks(SyncIntent_BreakPause));
    CHECK(!sync_intent_is_breaks(SyncIntent_LimitDay) && !sync_intent_is_breaks(SyncIntent_None));
    // They change the play timer's rules: a timer write, and not a harmless one.
    CHECK(sync_intent_needs_timer_writes(SyncIntent_BreakInterval) && sync_intent_needs_timer_writes(SyncIntent_BreakPause));
    CHECK(sync_intent_on_console(SyncIntent_BreakInterval) && !sync_intent_harmless(SyncIntent_BreakPause));
    CHECK(!strcmp(sync_reason_name(SyncReason_BreaksOff), "breaks_off"));
    CHECK(!strcmp(sync_reason_name(SyncReason_NoRules), "no_rules"));
    CHECK(!strcmp(sync_reason_name(SyncReason_AlarmNeeded), "alarm_needed"));
}

static void test_time_request_answer(void)
{
    SyncIntent in;
    CHECK(sync_apply_parse("time_request_answer", "0123abcd:30", 11, &in) == SyncReason_None);
    CHECK(in.kind == SyncIntent_BonusTime && in.minutes == 30 && !strcmp(in.profile, "0123abcd"));
    CHECK(sync_apply_parse("time_request_answer", "0123abcd:0", 10, &in) == SyncReason_None && in.minutes == 0);
    CHECK(sync_apply_parse("time_request_answer", "0123abcd:4", 10, &in) == SyncReason_OutOfRange);
    CHECK(sync_apply_parse("time_request_answer", "0123abcd:181", 12, &in) == SyncReason_OutOfRange);
    CHECK(sync_apply_parse("time_request_answer", "0123ABCD:30", 11, &in) == SyncReason_Invalid);
    CHECK(sync_apply_parse("time_request_answer", "123:30", 6, &in) == SyncReason_Invalid);
    CHECK(sync_apply_parse("time_request_answer", "30", 2, &in) == SyncReason_Invalid);
    CHECK(sync_intent_is_one_shot(SyncIntent_BonusTime));
}

int main(void)
{
    test_interval();
    test_pause();
    test_week_budget();
    test_group();
    test_kinds();
    test_time_request_answer();
    return CHECK_DONE("apply: break orders assertions passed");
}
