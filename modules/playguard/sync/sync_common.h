// sync_common — the play time a group of linked consoles shares in a day
// (sync_group.h is the group itself). Each console's agent works it out for
// its own console, every minute and when another console tells something new:
//
//     this console's limit today = the day's limit - what the other consoles
//                                  count for, never below 0 nor above it
//
// (the day's limit plus the extra time the group was given for today,
// `extra_min` of sync_group.h: one amount for the whole group, never one per
// console). The day's limit is the one the parent set for this day of the
// week, a play-time setting the group keeps the same on all its consoles
// (sync_time.h): the group has no quota of its own. `quota_min` below is that
// limit; a day without a limit shares nothing ("off").
//
// and hands it to the local rules (sync_rules.h), which lower the day's limit
// with it as they do for the weekly budget. A single writer per console, no
// console ever writes another one's limit.
//
// What another console counts for:
//
//   - online, its state of today: what it played (the console's own count,
//     `timer.spent_raw_min`; else `timer.used_min`; else the play log's);
//   - online, its state of another day (asleep since, or its midnight has not
//     come): nothing, yesterday's time is never counted today;
//   - away (offline, or nothing known of it) for SYNC_COMMON_GRACE_MS or more:
//     what it last told of today, plus the group's *offline buffer*
//     (`offline_cap_min`, 15 min unless the parent said otherwise): the time it
//     may still play alone, set aside so that the group never plays more than
//     the quota. It comes back to the others as soon as that console is seen
//     again. A network that drops for a moment changes nothing.
//
// plus the group's `reserved_min`: the part kept for a console that never
// comes online and has its own fixed limit.
//
// A console that loses the broker itself is *isolated*: after the same grace
// it keeps what the others had played when it last knew, and may play the
// offline buffer at most beyond what it had played when the link went
// (`lost_at`), each day it stays alone. Its own record
// (`sync/common_state.txt`, bl_kv with a `schema`) keeps that across a
// restart, so that restarting the console does not give the buffer again.
//
// While two linked consoles tell different settings, the stricter applies on
// each and the document says `conflict`: the day's limit while a console has
// not taken the group's yet (a moment, or until PlayGuard leaves the screen:
// the lower of the two), and the group's own settings changed on two consoles
// at once, at the same revision (the lower buffer, the higher reserve, the
// lower extra time), until the parent saves the group again.
//
// Nobody is locked out by what is not known: a day that cannot be told, a
// console that has not said anything yet right after the link came up
// (SYNC_COMMON_SETTLE_MS), a day without a limit and a console whose limits
// cannot be read lower nothing. Extra
// time given on this console stays on top (sync_rules_effective), and
// unlinking, on the console itself, ends the rule at once.
//
// The document (`<base>/playguard/common`, retained, and the same text in
// `nand/<system>/sync/common.json` for PlayGuard), schema 1:
//     {"schema":1,"group":"7f3a9c21","active":true,"status":"degraded",
//      "local_date":"2026-12-29","quota_min":120,"offline_cap_min":15,
//      "reserved_min":0,"extra_min":0,"conflict":false,"applied":true,"limit_min":70,
//      "own_min":40,"others_min":50,"played_min":90,"left_min":30,
//      "members":[{"id":"1a2b3c4d","online":false,"how":"away",
//                  "used_min":35,"buffer_min":15,"counted_min":50}]}
//   status: "off" (no group, or no limit today), "waiting" (not known yet: the last
//           limit known for today stays, else none), "ok", "degraded" (a
//           member is away, or told nothing of today: the common time may be
//           off), "isolated" (this console lost the broker; it only says so
//           once back, the other consoles say it meanwhile).
//   how:    "live", "away", "stale" (its state is of another day), "unknown"
//           (online, no state read).
//   extra_min: the extra time the group has today (0: none); `limit_min` and
//              `left_min` count it, `quota_min` stays the day's limit.
//   limit_min: this console's ceiling today, before any extra time given on it.
//   left_min:  what this console may still play of the common time.
//   own_min, played_min, left_min: null when this console's own count is not known.
//
// No allocation, no console call, no clock: the agent gives the readings.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"
#include "sync_group.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_COMMON_SCHEMA       1
#define SYNC_COMMON_STATE_SCHEMA 1
#define SYNC_COMMON_TOPIC        "common"
// How long a console (this one, or a member) may be away before it counts as
// lost: a Wi-Fi that drops and comes back writes no limit. A build may give
// its own (the host agent's smoke test does).
#ifndef SYNC_COMMON_GRACE_MS
#define SYNC_COMMON_GRACE_MS     120000ULL
#endif
// After the link comes up, the time the retained documents take to arrive.
#ifndef SYNC_COMMON_SETTLE_MS
#define SYNC_COMMON_SETTLE_MS    15000ULL
#endif
#define SYNC_COMMON_DOC_MAX      1536
#define SYNC_COMMON_KEPT_MAX     128
#define SYNC_COMMON_STATE_MAX    256

typedef enum {
    SyncCommon_Off,
    SyncCommon_Waiting,
    SyncCommon_Ok,
    SyncCommon_Degraded,
    SyncCommon_Isolated,
} SyncCommonStatus;

typedef enum {
    SyncCommonHow_Live,
    SyncCommonHow_Away,
    SyncCommonHow_Stale,
    SyncCommonHow_Unknown,
} SyncCommonHow;

const char *sync_common_status_name(SyncCommonStatus s);
const char *sync_common_how_name(SyncCommonHow h);

// The agent's record, kept across a restart.
typedef struct {
    char     date[11];      // the day `others_min` and `lost_at_min` are of; "": none
    int32_t  others_min;    // what the other consoles counted for when last known, -1 not known
    int32_t  lost_at_min;   // what this console had played when it lost the broker, -1: not lost
    BlKvFile file;
    char     kept[SYNC_COMMON_KEPT_MAX];
} SyncCommonState;

void   sync_common_state_clear(SyncCommonState *s);
void   sync_common_state_parse(SyncCommonState *s, const char *text, size_t len);
bool   sync_common_state_may_write(const SyncCommonState *s);
size_t sync_common_state_write(const SyncCommonState *s, char *out, size_t cap);

typedef struct {
    const SyncGroup      *group;      // this console's (NULL: none)
    const SyncGroupPeers *peers;
    // What the group shares today: the limit the parent set for this day of
    // the week, the group's (sync_time.h). Not `limit_ok`: none today, or not
    // known: no common time. `limit_differs`: a linked console tells another
    // one, `limit_min` is the lower of them.
    bool                  limit_ok;
    uint16_t              limit_min;  // 0..1439
    bool                  limit_differs;
    const char           *date;       // today, "YYYY-MM-DD"; "" or NULL: not known
    bool                  spent_ok;   // this console's own count of today is known
    uint32_t              spent_s;
    bool                  link;       // the broker is joined
    uint64_t              link_at_ms; // since when it is, or is not (the agent's uptime clock)
    uint64_t              now_ms;
} SyncCommonInput;

typedef struct {
    char          id[SYNC_ID_LEN + 1];
    int8_t        online;        // 1, 0, -1 not known
    SyncCommonHow how;
    int32_t       used_min;      // what it told of today, -1 nothing
    int32_t       buffer_min;    // the offline buffer set aside for it
    int32_t       counted_min;   // used + buffer
} SyncCommonMember;

typedef struct {
    SyncCommonStatus status;
    bool     apply;            // `limit_min` is today's ceiling for this console
    uint16_t limit_min;
    uint16_t quota_min;        // the day's limit the group shares, and the settings in effect (the stricter ones on a conflict)
    uint16_t offline_cap_min;
    uint16_t reserved_min;
    uint16_t extra_min;        // the group's extra time today (the lower one on a conflict), 0: none
    bool     conflict;
    int32_t  own_min;          // -1 not known
    int32_t  others_min;       // -1 not known (waiting with nothing remembered)
    int32_t  played_min;       // own + others, -1 not known
    int32_t  left_min;         // what this console may still play of it (extra time not counted), -1 not known
    SyncCommonMember members[SYNC_GROUP_MEMBERS_MAX];
    size_t   n_members;        // the linked ones
} SyncCommonPlan;

// The plan for these readings. `st` is the record: read, and brought up to
// date (returns whether it changed and is to be saved; a change of
// `others_min` alone may wait, the agent saves it now and then).
bool sync_common_plan(const SyncCommonInput *in, SyncCommonState *st, SyncCommonPlan *out);

// The document for `plan` (`group`: this console's, for its id; `date` as
// given to the plan). 0 when it does not fit.
size_t sync_common_build(const SyncCommonPlan *plan, const SyncGroup *group, const char *date, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
