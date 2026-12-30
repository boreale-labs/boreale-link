// sync_exec — carries out an order (SyncIntent) on the console through the
// service layer (core/pctl_ops.h), exactly as a press on the console would:
// every write goes through core_change_allowed() (read-only mode) and the
// play-timer gate; when the timer counts down, parental controls are
// unlocked for the write with the stored PIN and locked again right after,
// also when the write failed. Shared by the agent sysmodule and PlayGuard
// (which then records the change in its history from the outcome).
//
// What has to survive between runs (extra time to put back, the console
// lock's saved limits, an unlock not yet locked again) is in SyncRecords:
// the agent keeps it in sync/agent_state.txt, PlayGuard in config.json.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "../core/pctl_ops.h"
#include "bl_kv.h"
#include "sync_apply.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    // Extra time / no more play today: weekday `extra_weekday` (-1: none)
    // went from `extra_base` to `extra_value` minutes on `extra_date`.
    int8_t   extra_weekday;
    char     extra_date[11];
    uint16_t extra_base, extra_value;
    // Console lock: on, and the seven limits it replaced (when known).
    bool     console_lock;
    bool     console_lock_prev_ok;
    uint16_t console_lock_prev[7];
    // Unlocked for a write that has not been locked again yet.
    bool     relock_pending;
} SyncRecords;

// A bedtime turned off to close the "time's up" screen and not set again yet
// (sync_exec_close_screen): its weekday, start and end. It has its own file,
// sync/bedtime_off.txt of the system's folder, which the agent and PlayGuard
// both read and write: read it again before using it.
#define SYNC_BEDTIME_SCHEMA 1u

typedef struct {
    bool    off;
    uint8_t weekday, hour, minute, end_hour, end_minute;
    BlKvFile file;       // unknown keys, kept on a rewrite
    char     kept[128];
} SyncBedtime;

// `text` NULL or empty: no record. A newer schema: no record, and never
// written over.
void   sync_bedtime_parse(SyncBedtime *b, const char *text, size_t len);
// 0 when it does not fit, or must not be written over.
size_t sync_bedtime_write(const SyncBedtime *b, char *out, size_t cap);

void sync_records_clear(SyncRecords *r);
// Flat "key=value" form (sync/agent_state.txt, sync/nro_state.txt).
size_t sync_records_write(const SyncRecords *r, char *out, size_t cap);
void   sync_records_parse(SyncRecords *r, const char *text, size_t len);   // nothing from a newer schema

// A file of its own for them (sync/agent_state.txt): `schema` and the keys it
// does not know kept. `f` must not move once read: `file.kept` points into it.
#define SYNC_RECORDS_SCHEMA 1u
typedef struct {
    BlKvFile file;
    char     kept[256];
    uint32_t nro_save;   // PlayGuard's save they follow (sync_records_agent_newer), 0 unknown
} SyncRecordsFile;
void   sync_records_file_parse(SyncRecordsFile *f, SyncRecords *r, const char *text, size_t len);
size_t sync_records_file_write(const SyncRecordsFile *f, const SyncRecords *r, char *out, size_t cap);   // 0: a newer file, left as it is

// Whose records are the last ones, the agent's or PlayGuard's. Not told by the
// files' times, which a console clock set back turns round: PlayGuard numbers
// each save of nro_state.txt (`save`), and agent_state.txt says which one the
// agent had read (`nro_save`). The same: the agent changed them since. Another:
// PlayGuard saved after it. 0 on a side (an older version): `by_time`.
uint32_t sync_records_save(const char *text, size_t len);   // nro_state.txt's `save`, 0 none
bool     sync_records_agent_newer(uint32_t save, uint32_t nro_save, bool by_time);

typedef struct {
    bool         remote_timer_writes;
    int          weekday;        // today, 0 = Sunday (the console's local time)
    const char  *today;          // "YYYY-MM-DD"
    SyncRecords *rec;            // read and updated
    // A saved profile's limits (Sunday first, PT_DAY_NOLIMIT for none).
    bool (*profile_days)(void *ctx, const char *name, uint16_t days[7]);
    // Saves the records on the SD card before a write that needs them there
    // first (an unlock to lock again, the extra time to put back, the console
    // lock and its saved limits), as PlayGuard's own changes do: false
    // refuses the order (NXM_RC_NOT_SAVED), nothing written; a write that
    // then fails has the previous records saved again. NULL: the host saves
    // `rec` after (it is updated either way).
    bool (*save_records)(void *ctx, const SyncRecords *rec);
    void *ctx;
    // The limits a parent gives (a day, the week, today, a profile, no limit
    // at all), handed over before the console changes: while the local rules
    // are on (rules.json), the agent holds the console at or below the week
    // kept there, so a limit written to the console alone is undone within a
    // minute. The host keeps the days of `mask` (bit 0 = Sunday) of `days` as
    // the week the parent set, and lowers them in place to what the rules
    // leave of them: never above what was given. False: they could not be
    // saved, the order is refused (NXM_RC_NOT_SAVED), nothing written.
    // days_done() follows every take_days() that returned true: `written`
    // false when the console kept its limits, for the host to put its week
    // back. NULL (both): a write that is no parent's (the rules' own).
    bool (*take_days)(void *ctx, uint16_t days[7], uint8_t mask);
    void (*days_done)(void *ctx, bool written);
    // While the local rules hold today below what the parent set (`console`:
    // the limit it has now), the parent's limit in *limit: extra time is
    // counted from it, not from the end of a block of play. False: today's
    // limit is nobody's but the parent's. NULL: always so.
    bool (*parent_today)(void *ctx, uint16_t console, uint16_t *limit);
    // For sync_exec_close_screen, which does nothing without the first three:
    // the record of sync/bedtime_off.txt as just read, and its writing (false:
    // not on the card); waits that many ms; the local time of day, in minutes,
    // when known.
    SyncBedtime *bedtime;
    bool (*save_bedtime)(void *ctx, const SyncBedtime *b);
    void (*wait_ms)(void *ctx, uint32_t ms);
    bool local_min_ok;
    int  local_min;
} SyncExecCtx;

typedef enum {
    SyncChange_None = 0,
    SyncChange_Limits,       // before/after: 7 limits
    SyncChange_Level,        // 1 value
    SyncChange_Custom,       // 3 values: age, posting, communication
    SyncChange_Vr,           // 1 value
    SyncChange_Alarm,        // 1 value: 1 = alarm off (history's "alarm")
    SyncChange_Bedtime,      // before/after: alarm and end of day 0..6, as hh*60+mm, -1 off
    SyncChange_Unlock,
    SyncChange_Relock,
    SyncChange_ConsoleLock,  // 1 value: 0 off, 1 on
} SyncChange;

typedef struct {
    Result     rc;
    bool       applied;        // the console holds what was asked (already, or now)
    bool       changed;        // something was written
    SyncReason reason;         // why not, when !applied
    SyncChange change;
    int        n;              // values in before / after
    int        before[7], after[7];
    bool       did_unlock;     // unlocked for the write
    bool       relock_failed;  // and could not lock again: the console may still be unlocked
    bool       records_changed;
    int        console_lock_after;   // -1 unchanged, else the console lock's new state (0 / 1)
    // Where the change comes from, for the history ("remote", "remote_extra",
    // "remote_stop", "remote_console_lock", "remote_profile", "remote_restore_extra").
    const char *source;
} SyncOutcome;

void sync_outcome_init(SyncOutcome *o);

// After a write that unlocked a counting timer and locked again: with a
// bedtime set, the console has been seen to leave the timer off, its "time's
// up" screen still shown (PlayGuard#867). Starts it (1451) when it is off,
// locked and today has a bedtime; nothing otherwise.
void sync_exec_resume_timer(void);

// The "time's up" screen with a bedtime set (PlayGuard#867): starting the
// timer does not close it, turning the bedtime off and setting it again does
// (seen on a Switch Lite and another console). Call it after a limit write
// that found the console restricted (1455), unlocked for it and locked it
// again. When the console is no longer restricted, today has a bedtime and it
// is not within its hours: records the bedtime (save_bedtime, before anything
// changes), turns it off, waits (wait_ms), sets it again. Does nothing without
// bedtime, save_bedtime, wait_ms or local_min_ok. Unlocks and locks around
// each of the two writes; `out` gets relock_failed.
void sync_exec_close_screen(const SyncExecCtx *ctx, SyncOutcome *out);

// How long the bedtime stays off: the wait seen to close the screen.
#define SYNC_SCREEN_WAIT_MS 5000u

// The first half of sync_exec_close_screen, for a host that cannot block while
// it waits (PlayGuard's screen): same conditions (wait_ms not needed), records
// the bedtime and turns it off. True when it is off: call
// sync_exec_restore_bedtime() SYNC_SCREEN_WAIT_MS later. False: nothing left to
// do (the record stays only if the bedtime could not be set again).
bool sync_exec_bedtime_off(const SyncExecCtx *ctx, SyncOutcome *out);

// Sets the recorded bedtime again, after a restart, a crash or a write that
// did not go through: call it at start and, while bedtime->off, now and
// then. Reads the console back before dropping the record; a bedtime already
// on that day (set since) is kept. True when the record was dropped.
bool sync_exec_restore_bedtime(const SyncExecCtx *ctx, SyncOutcome *out);

// Carries out a console intent (sync_intent_on_console). The caller has
// already checked the policy; this checks remote_timer_writes again.
void sync_exec(const SyncIntent *in, const SyncExecCtx *ctx, SyncOutcome *out);

// The week the parent set, as far as the console tells: its limits, or the
// ones the console lock replaced, without the extra time (or "no more play")
// still on its weekday. What rules.json starts from when a rule is turned on.
void sync_exec_parent_week(const PtState *pt, const SyncRecords *r, uint16_t out[7]);

// Extra time or no more play added on an earlier day is still on its
// weekday: puts the usual limit back (as PlayGuard does the next day). Does
// nothing (returns false) when there is nothing to put back; drops the
// record when the limit changed since.
bool sync_exec_restore_extra(const SyncExecCtx *ctx, SyncOutcome *out);

#ifdef __cplusplus
}
#endif
