// sync_time — the play-time settings a group of linked consoles keeps the same
// (sync_group.h is the group). As soon as two consoles are linked, what the
// parent sets for the play time on any of them is the whole group's:
//
//   - the limit of each day of the week (the week the parent set, rules.json's
//     `nominal`), which is also what the group shares in a day (sync_common.h);
//   - the weekly limit and the day the week begins on;
//   - the pauses;
//   - the bedtime (alarm and end, the same every day or not), where a console
//     can tell and hold one;
//   - what the console does when the time is up (the software suspended, or a
//     warning only) and whether its "time's up" alarm sounds.
//
// Each console tells its settings in its card (`time`, sync_group.h) with a
// revision. A change made on a console is a new revision, above every one it
// has seen; the others take the highest. So the last change wins, whichever
// console it was made on, and a console that was away catches up from the
// retained card when it comes back. No clock is compared: the consoles' clocks
// drift.
//
//   - a higher revision on a linked console: taken, whole (a change made here
//     meanwhile, unseen by the others, is lost: it was not the last one);
//   - a change here: told as a new revision;
//   - the same revision, different settings (two consoles changed at once, or
//     were linked with different settings and the asker's have not come): the
//     stricter of each setting, as a new revision. Every console works out the
//     same, so they settle without the parent;
//   - when the link is made, the console that asked gives its settings (a new
//     revision of its own).
//
// A setting a console cannot tell or hold (no bedtime on that firmware) is
// left out of what it tells and of what it takes, never an error.
//
// The card's `time` object:
//     {"rev":7,"days":[60,60,60,60,60,120,120],"week_budget_min":0,
//      "week_first_day":1,"breaks":{"interval":30,"pause":5},
//      "bedtime":{"on":true,"start":1260,"end":420}}
//   days:    Sunday first, minutes 0..1440, 1440 = no limit.
//   breaks:  null: none.
//   bedtime: null: not told, or it differs from day to day; {"on":false};
//            start and end are minutes of the day, `end` null where the
//            console does not tell one.
//   bed_days: only for a bedtime that differs from day to day, seven entries
//            Sunday first: null (none that day) or [start,end].
//   warn_only, alarm_off: true or false, left out when not told.
// The last three are keys an older version skips.
//
// The agent's record (`nand/<system>/sync/time_state.json`, schema 1):
// `{"schema":1,"time":{…}}`, the settings and the revision this console last
// told or took, so that a change is told from what it was, across a restart. A
// newer schema is "no record", and never written over.
//
// No allocation, no console call, no clock.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_json.h"
#include "bl_jread.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_TIME_STATE_SCHEMA 1
#define SYNC_TIME_NOLIMIT      1440   // a day without a limit, as the wire says it
#define SYNC_TIME_BUDGET_MAX   (7 * 24 * 60)
#define SYNC_TIME_END_UNKNOWN  0xFFFFu
#define SYNC_TIME_STATE_MAX    512    // the record, at most
#define SYNC_TIME_TOKENS       96     // the tokens of a record
#define SYNC_TIME_BED_BY_DAY   2      // `bed`: it differs from day to day (bed_days_*)

typedef struct {
    bool     set;               // settings are told (false: nothing known, the rest is empty)
    uint32_t rev;
    uint16_t days[7];           // Sunday first, 0..SYNC_TIME_NOLIMIT
    uint16_t week_budget_min;   // 0: none
    uint8_t  week_first_day;    // 0 = Sunday
    bool     breaks;            // the pauses are on
    uint16_t break_interval_min, break_pause_min;
    int8_t   bed;               // -1 not told, 0 off, 1 the same every day, SYNC_TIME_BED_BY_DAY
    uint16_t bed_start;         // minutes of the day, when on
    uint16_t bed_end;           // when on; SYNC_TIME_END_UNKNOWN: not told
    uint8_t  bed_days_on;       // by day: a bit per day, Sunday first
    uint16_t bed_day_start[7], bed_day_end[7];
    int8_t   warn_only;         // -1 not told, 0 the software is suspended, 1 a warning only
    int8_t   alarm_off;         // -1 not told, 0 the alarm sounds, 1 it does not
} SyncTime;

void sync_time_clear(SyncTime *t);
// The bedtime of day `d` (0 = Sunday), however it is told. false: not told.
bool sync_time_bed_day(const SyncTime *t, int d, bool *on, uint16_t *start, uint16_t *end);
// The bedtimes of a week (`on`: a bit per day); the same every day is told as such.
void sync_time_set_bed_days(SyncTime *t, uint8_t on, const uint16_t start[7], const uint16_t end[7]);
// The `time` object at token `obj` of `toks`. Anything unusable (no seven
// days, a value out of range) leaves `set` false; unknown keys are skipped.
void sync_time_read(SyncTime *t, const char *text, const BlJTok *toks, int n, int obj);
// The object, as a value (after bl_json_key).
void sync_time_put(BlJson *j, const SyncTime *t);

// The same settings, whatever the revisions. What one of the two does not
// tell (the bedtime, its end) is not compared.
bool sync_time_same(const SyncTime *a, const SyncTime *b);
// `t` takes from `from` what it does not tell itself (the bedtime, its end).
void sync_time_fill(SyncTime *t, const SyncTime *from);
// The stricter of each setting of `a` and `b`, into `a` (its revision stays):
// the lower limit of each day, the lower weekly limit, the pauses that come
// sooner, the bedtime that starts earlier and ends later, the software
// suspended (a warning only while the pauses are on and one says so: they need
// it), the alarm sounding.
void sync_time_stricter(SyncTime *a, const SyncTime *b);

// The agent's record.
typedef struct {
    bool     known;   // `last` holds what this console last told or took
    bool     newer;   // a record of a newer schema: kept in memory only
    SyncTime last;
} SyncTimeState;

void   sync_time_state_clear(SyncTimeState *s);
void   sync_time_state_parse(SyncTimeState *s, const char *text, size_t len);
size_t sync_time_state_write(const SyncTimeState *s, char *out, size_t cap);   // 0: newer, nothing known, or no room

typedef enum {
    SyncTimeAct_None,
    SyncTimeAct_Tell,    // this console's settings changed (or it asked for the link): a new revision of its own
    SyncTimeAct_Take,    // a linked console has a higher revision: `set` is to be held here
    SyncTimeAct_Merge,   // the same revision, different settings: `set` (the stricter) is to be held, a new revision
} SyncTimeAct;

const char *sync_time_act_name(SyncTimeAct a);

typedef struct {
    SyncTimeAct act;
    SyncTime    set;    // what this console tells once done (its revision included)
    int         from;   // Take: which of `others` it comes from; else -1
    bool        write;  // `set` differs from what the console holds: it is to be written there
} SyncTimePlan;

// What to do. `local`: what this console holds now (its `rev` is not looked
// at; not `set`: it cannot be read, nothing is done). `others`: what the
// linked consoles tell (NULL or not `set`: nothing known of that one).
// `asked`: this console asked for a link that was just confirmed.
void sync_time_plan(const SyncTime *local, const SyncTimeState *st, const SyncTime *const *others, size_t n, bool asked,
                    SyncTimePlan *out);
// The plan was carried out (the console holds `plan->set`, or told it).
void sync_time_done(SyncTimeState *st, const SyncTimePlan *plan);

#ifdef __cplusplus
}
#endif
