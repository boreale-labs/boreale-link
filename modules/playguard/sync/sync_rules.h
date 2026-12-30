// sync_rules — the play timer's local rules, applied by the agent without the
// remote link: PlayGuard keeps the week the parent set (the *nominal* week) in
// `nand/<system>/rules.json`, and the agent keeps the console's limits at or
// below it, by the rules, every minute. The console only holds one limit per
// weekday, so a rule can only act by writing that limit at the right time;
// what is written is the *effective* week.
//
// What this file does is the part every rule shares; each rule adds its own
// to sync_rules_effective() (the pauses, sync_breaks.h; the weekly budget,
// sync_week.h; the time shared with the linked consoles, sync_common.h):
//
//   - rules.json read with the `schema` rule (docs/contributing/formats.md of
//     PlayGuard): a missing, malformed or newer file is "no rules", never an
//     error and never written over (the agent only reads it);
//   - the effective week, never above the nominal one (but for extra time:
//     a console's own, and the group's, on the day they are for);
//   - what to write: only the days that differ, a limit is lowered at once,
//     and raised again only when the agent itself had lowered it, so that a
//     limit someone else set is left alone;
//   - rules switched off: the nominal week comes back at once, on the days
//     the agent had lowered;
//   - the agent's own record of what it wrote (rules_state.txt, bl_kv with a
//     `schema`), so that an agent that restarts still knows which limits are
//     its own.
//
// Safe fallback: when the agent stops, the console keeps the last effective
// week, which is never above the nominal one: time permitted is lost, a
// ceiling never. No allocation, no console call: the agent reads and writes
// the console, this decides.
//
// rules.json, schema 1 (the keys the agent reads; others are skipped):
//     {"schema":1,"active":true,"nominal":[60,60,60,60,60,60,1440]}
//   nominal: seven limits, Sunday first, minutes 0..1440, 1440 = no limit.
//   active:  false puts the nominal week back (the rules are off).
//   week_budget_min: the weekly play budget, minutes 1..10080; 0 or absent: none.
//   week_first_day:  the day the week begins on (0 = Sunday), 1 (Monday) when
//                    absent; PlayGuard writes the one the parent chose.
//   breaks:  {"interval":30,"pause":5}, minutes both (sync_breaks.h); absent
//            or unusable is off.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"
#include "sync_week.h"
#include "sync_breaks.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_RULES_SCHEMA       1
#define SYNC_RULES_STATE_SCHEMA 1
// How often the agent reads the play time and applies the rules.
#define SYNC_RULES_EVERY_MS     60000ULL
// "No limit", as the console's layer says it (core/pctl_ops.h PT_DAY_NOLIMIT);
// the wire and rules.json say 1440 minutes.
#define SYNC_RULES_NOLIMIT      0xFFFFu
#define SYNC_RULES_WIRE_NOLIMIT 1440
#define SYNC_RULES_KEPT_MAX     128
// The most rules.json is rewritten to (the agent's text buffer holds what it reads).
#define SYNC_RULES_FILE_MAX     1024

typedef struct {
    bool     valid;        // a readable schema-1 file with its seven limits
    bool     active;       // the rules apply (false: they were switched off)
    uint16_t nominal[7];   // Sunday first, SYNC_RULES_NOLIMIT for none
    uint16_t week_budget_min;   // 0: no weekly budget
    int      week_first_day;    // 0 = Sunday, 1 when not said
    SyncBreaks breaks;     // the eye-care pauses; `enabled` false when absent or unusable
} SyncRules;

void sync_rules_clear(SyncRules *r);
// The whole file. Anything unusable leaves `valid` false.
void sync_rules_parse(SyncRules *r, const char *text, size_t len);

// rules.json with its `breaks` set to `b` (NULL, or not enabled: the key
// removed), every other key kept as written, a newer version's too. Only a
// file sync_rules_parse reads as valid is rewritten; false (nothing written to
// `out`) for any other, or when `cap` is too small. The pauses are the one
// part of rules.json the agent writes (an order from Home Assistant), with the
// weekly budget and the week below.
bool sync_rules_set_breaks(const char *text, size_t len, const SyncBreaks *b, char *out, size_t cap, size_t *n);

// The same for `week_budget_min` (0: the key removed; above SYNC_WEEK_BUDGET_MAX:
// false). The budget is PlayGuard's setting, which Home Assistant's number
// *Weekly limit* also sets; `week_first_day` and the nominal week stay as written.
bool sync_rules_set_week_budget(const char *text, size_t len, uint16_t budget_min, char *out, size_t cap, size_t *n);

// The same for `week_first_day` (0 = Sunday .. 6): the group's, when the linked
// consoles keep their play-time settings the same (sync_time.h).
bool sync_rules_set_week_first_day(const char *text, size_t len, int first_day, char *out, size_t cap, size_t *n);

// The same for the week the parent set (`nominal`, Sunday first,
// SYNC_RULES_NOLIMIT for none) and whether the rules apply (`active`): for a
// limit given while they do (an order from Home Assistant), which else would
// be lowered back to the old week, and for a rule turned on or off by one.
bool sync_rules_set_week(const char *text, size_t len, const uint16_t nominal[7], bool active, char *out, size_t cap,
                         size_t *n);
// `r`'s week takes the days of `mask` (bit 0 = Sunday); 24 h or more is no limit.
void sync_rules_take_days(SyncRules *r, const uint16_t days[7], uint8_t mask);

// What the agent last wrote, per day, SYNC_RULES_NOLIMIT-free: a day it has
// not written is SYNC_RULES_NONE.
#define SYNC_RULES_NONE 0xFFFEu
typedef struct {
    uint16_t written[7];
    BlKvFile file;
    char     kept[SYNC_RULES_KEPT_MAX];
} SyncRulesState;

void   sync_rules_state_clear(SyncRulesState *s);
void   sync_rules_state_parse(SyncRulesState *s, const char *text, size_t len);
bool   sync_rules_state_may_write(const SyncRulesState *s);
size_t sync_rules_state_write(const SyncRulesState *s, char *out, size_t cap);

// What the rules see of the day. `spent_s`: today's play time as the console
// counts it (1952), when `spent_ok`. `weekday`: 0 = Sunday, -1 not known.
// The rest is for the weekly budget (all optional): the agent's day ledger,
// the play log's seconds per day (k days back, today first) and the limits
// the console holds now, so that a day to come is not rewritten for a few
// minutes.
typedef struct {
    int         weekday;
    bool        spent_ok;
    uint32_t    spent_s;
    const char *date;      // "YYYY-MM-DD" or ""
    const SyncWeekLedger *ledger;
    bool        journal_ok;
    uint32_t    journal_s[SYNC_WEEK_JOURNAL_DAYS];
    const uint16_t *console;
    // The pauses need the day's alarm to be the end-of-time message in warning
    // mode (the console would else stop the game at each pause, or say
    // nothing), and a clock that sleep does not stop: the user clock, POSIX
    // seconds, 0 when unknown.
    bool        breaks_ok;
    uint64_t    at_s;
    uint16_t    extra_min;   // extra time given today (minutes above the limit it replaced), 0 for none
    uint32_t    day_s;       // seconds since local midnight, 0 when not known
    // The time the linked consoles share (sync_common.h): today's ceiling for
    // this console, when `common_ok`. Extra time stays on top of it.
    bool        common_ok;
    uint16_t    common_min;
    // The extra time the group was given today (already in `common_min`): it
    // lifts today's limit above the parent's week, as far as the ceiling allows.
    uint16_t    common_extra_min;
} SyncRulesInput;

// More was played than the day has lasted: the console has not put its counter
// back to zero yet, and what it tells is yesterday's.
bool sync_rules_spent_of_yesterday(const SyncRulesInput *in);

// The weekly budget's plan for these readings, as sync_rules_effective uses it
// (what was played this week, what is left). false, and `p` cleared, when no
// budget applies (rules off, not valid, none set) or the date is not known.
bool sync_rules_week(const SyncRules *r, const SyncRulesInput *in, SyncWeekPlan *p);

// The effective week: the nominal one lowered by the rules, never above it
// (today's extra time, `extra_min`, raises today's limit on top of the rules).
// The pauses lower today's limit to the end of the block in progress (`breaks`
// holds what they remember between two calls, in memory; it is reset while
// they cannot apply). `breaks` may be NULL: no pauses.
void sync_rules_effective(const SyncRules *r, const SyncRulesInput *in, SyncBreaksState *breaks, uint16_t out[7]);

typedef struct {
    bool     write;       // something is to be written
    uint8_t  mask;        // the days to write (bit 0 = Sunday)
    uint16_t days[7];     // the new limits (meaningful where the mask is set)
    const char *why;      // for the log: "lower", "raise", "restore", "" when nothing
} SyncRulesPlan;

// What to write, given the week the console holds now (`console_ok`: it was
// read; else nothing is written), the effective week and the agent's record.
// Rules that are not valid change nothing (the nominal week is unknown). Does
// not touch `state`: sync_rules_wrote() after a write that succeeded.
void sync_rules_plan(const SyncRules *r, const SyncRulesState *state, const uint16_t console[7], bool console_ok,
                     const uint16_t effective[7], SyncRulesPlan *out);
// The group's extra time lifts today above the week the parent set, which
// sync_rules_plan does only for a day the agent wrote. `base`: the effective
// week without that extra time (`common_extra_min` 0, no pauses). Today is
// added to the plan when the console holds exactly `base` (the limit is where
// the rules keep it: nobody else set it) and `effective` is above it.
void sync_rules_plan_common_extra(const SyncRules *r, const uint16_t console[7], bool console_ok, int weekday,
                                  const uint16_t base[7], const uint16_t effective[7], SyncRulesPlan *p);
// The console lock (every limit at 0) is not the rules' to lift, even on a
// day whose 0 was the agent's own: a plan may then only lower.
void sync_rules_plan_locked(SyncRulesPlan *p, const uint16_t console[7]);
// The write went through: the days it wrote are the agent's own; a day put
// back to the nominal week is no longer.
void sync_rules_wrote(SyncRulesState *s, const SyncRules *r, const SyncRulesPlan *p);
// The parent's days of `mask` were written as `held`: below what they gave,
// the rules' doing, so raised again when these allow it; else the parent's own.
void sync_rules_held(SyncRulesState *s, const SyncRules *r, const uint16_t held[7], uint8_t mask);
// Whether the limit weekday `wd` has on the console is the rules' doing: the
// parent's own is then the nominal week's.
bool sync_rules_holds(const SyncRules *r, const SyncRulesState *s, int wd, uint16_t console);

#ifdef __cplusplus
}
#endif
