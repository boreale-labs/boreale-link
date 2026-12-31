// sync_ask — a child's request for more time, and the parent's answer to it.
// PlayGuard's child view makes the request (it asks, it grants nothing, so
// no PIN); the console publishes it retained on `<base>/playguard/time_request`
// with a `time_requested` event, and the parent answers with the order
// `time_request_answer` ("<id>:<minutes>", 0 minutes to decline). The answer
// is applied without a confirmation on the console because the parent turned
// "Time requests" on beforehand (sync.conf's `time_requests`, off by default),
// once, and only for the request that is waiting.
//
// One request at a time, kept in nand/<system>/sync/time_request.txt by
// whoever runs the engine (the agent, or PlayGuard without it): it outlives
// the app and a restart. No allocation, no I/O, no console call.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"
#include "sync_apply.h"
#include "sync_conf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_ASK_SCHEMA      1u
#define SYNC_ASK_ID_LEN      8        // lower-case hex
#define SYNC_ASK_TOPIC       "time_request"
#define SYNC_ASK_ENTITY      "time_request_answer"
#define SYNC_ASK_EVENT       "time_requested"
#define SYNC_ASK_MIN_MINUTES 5        // add_bonus_time's range
#define SYNC_ASK_MAX_MINUTES 180
#define SYNC_ASK_EXPIRE_S    1800     // unanswered
#define SYNC_ASK_COOLDOWN_S  300      // after a refusal or an expiry
#define SYNC_ASK_TEXT_MAX    512      // the file

typedef enum {
    SyncAsk_None = 0,
    SyncAsk_Pending,
    SyncAsk_Granted,
    SyncAsk_Declined,
    SyncAsk_Expired,
} SyncAskStatus;

// Why a request cannot be made now, for the button to say. The first that
// applies, in this order.
typedef enum {
    SyncAskBlock_None = 0,
    SyncAskBlock_Disabled,      // "Time requests" is off: the parent turns it on first
    SyncAskBlock_Newer,         // the file is a newer version's: left alone
    SyncAskBlock_LinkOff,       // the remote link is off or offline
    SyncAskBlock_PolicyOff,     // orders are refused
    SyncAskBlock_TimerWrites,   // remote_timer_writes is off
    SyncAskBlock_ReadOnly,
    SyncAskBlock_NoLimit,       // no limit today: nothing to add to
    SyncAskBlock_Pending,       // one is already waiting
    SyncAskBlock_Cooldown,      // refused or expired less than 5 minutes ago
    SyncAskBlock_Clock,         // the console's clock is not set
    SyncAskBlock_Invalid,       // minutes out of range
} SyncAskBlock;

typedef struct {
    SyncAskStatus status;
    char          id[SYNC_ASK_ID_LEN + 1];
    uint64_t      ts;            // made, POSIX seconds (the console's clock)
    uint64_t      answered_ts;   // granted, declined or expired
    char          day[11];       // "YYYY-MM-DD" it was made, "" unknown
    uint16_t      minutes;       // asked
    uint16_t      granted_min;   // given (granted)
    bool          told;          // the event was published
    bool          newer;         // the file read is a newer schema's: never written
    uint32_t      changes;       // counts the changes, for the host to save
    BlKvFile      file;
    char          kept[256];
} SyncAsk;

void sync_ask_init(SyncAsk *a);
// The file. Absent, empty or a newer schema: no request (a newer one is not
// written back). Unknown keys are kept.
void sync_ask_parse(SyncAsk *a, const char *text, size_t len);
// The file's content; 0 when it must not be written, or `cap` is too small.
size_t sync_ask_write(const SyncAsk *a, char *out, size_t cap);

// `limited_today` false: today has no limit. `now` 0: the clock is not set.
SyncAskBlock sync_ask_blocker(const SyncAsk *a, const SyncConf *conf, bool online, bool read_only, bool limited_today,
                              uint64_t now);
// Makes the request (the caller checked sync_ask_blocker). `seed` varies its id.
void sync_ask_make(SyncAsk *a, uint16_t minutes, uint64_t now, const char *day, uint64_t seed);
// Expires a waiting request: unanswered for SYNC_ASK_EXPIRE_S, another day, or
// the requests turned off. `day` NULL or "": not checked. True when it did.
bool sync_ask_tick(SyncAsk *a, bool enabled, uint64_t now, const char *day);
// Whether an answer for `id` can be applied: None, Expired (that request
// expired) or NoRequest (none waiting with this id).
SyncReason sync_ask_match(const SyncAsk *a, const char *id);
// The waiting request is granted (`minutes`, also by extra time given without
// an answer) or declined. False when none waits.
bool sync_ask_grant(SyncAsk *a, uint16_t minutes, uint64_t now);
bool sync_ask_decline(SyncAsk *a, uint64_t now);
void sync_ask_told(SyncAsk *a);

// The retained document; 0 when there is no request, or `cap` is too small:
// {"schema":1,"source":"agent","id":"1a2b3c4d","ts":…,"expires_ts":…,
//  "minutes":30,"status":"pending","granted_min":0}
size_t sync_ask_build(const SyncAsk *a, const char *source, char *out, size_t cap);

const char *sync_ask_status_name(SyncAskStatus s);
const char *sync_ask_block_name(SyncAskBlock b);   // "" for None

#ifdef __cplusplus
}
#endif
