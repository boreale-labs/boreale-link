// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_ask.h"

#include <stdio.h>
#include <string.h>

#include "bl_json.h"
#include "bl_trace.h"

static const char *const STATUS[] = { "none", "pending", "granted", "declined", "expired" };

const char *sync_ask_status_name(SyncAskStatus s)
{
    return (unsigned)s < sizeof(STATUS) / sizeof(STATUS[0]) ? STATUS[s] : "none";
}

const char *sync_ask_block_name(SyncAskBlock b)
{
    static const char *const NAMES[] = { "",          "requests_off", "newer",    "link_off", "policy_off",
                                         "timer_writes_disabled", "read_only", "no_limit_today", "pending",
                                         "cooldown",  "clock_unknown", "invalid" };
    return (unsigned)b < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[b] : "";
}

void sync_ask_init(SyncAsk *a)
{
    memset(a, 0, sizeof(*a));
    bl_kv_file_init(&a->file, a->kept, sizeof(a->kept));
}

static bool id_valid(const char *s)
{
    if (strlen(s) != SYNC_ASK_ID_LEN) return false;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'))) return false;
    return true;
}

// A whole number of seconds; false for anything else.
static bool seconds(const char *s, uint64_t *out)
{
    uint64_t v = 0;
    if (!*s || strlen(s) > 18) return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
        v = v * 10 + (uint64_t)(*s - '0');
    }
    *out = v;
    return true;
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    SyncAsk *a = (SyncAsk *)ctx;
    uint32_t u = 0;
    bool b = false;
    if (!strcmp(key, "id")) {
        if (id_valid(value)) memcpy(a->id, value, SYNC_ASK_ID_LEN + 1);
    } else if (!strcmp(key, "status")) {
        for (unsigned i = 0; i < sizeof(STATUS) / sizeof(STATUS[0]); i++)
            if (!strcmp(value, STATUS[i])) a->status = (SyncAskStatus)i;
    } else if (!strcmp(key, "ts")) {
        seconds(value, &a->ts);
    } else if (!strcmp(key, "answered_ts")) {
        seconds(value, &a->answered_ts);
    } else if (!strcmp(key, "day")) {
        if (strlen(value) == 10) memcpy(a->day, value, 11);
    } else if (!strcmp(key, "minutes")) {
        if (bl_parse_uint(value, 0, 1440, &u)) a->minutes = (uint16_t)u;
    } else if (!strcmp(key, "granted_min")) {
        if (bl_parse_uint(value, 0, 1440, &u)) a->granted_min = (uint16_t)u;
    } else if (!strcmp(key, "told")) {
        if (bl_parse_bool(value, &b)) a->told = b;
    } else {
        bl_kv_keep(&a->file, key, value);
    }
}

void sync_ask_parse(SyncAsk *a, const char *text, size_t len)
{
    sync_ask_init(a);
    if (!text || !len) return;
    const uint32_t schema = bl_kv_schema(text, len);
    if (schema == 0 || schema > SYNC_ASK_SCHEMA) {
        BL_TRACE(BL_LOG_WARN, "ask", "the request's file is of a newer version: left alone");
        a->newer = true;
        return;
    }
    bl_kv_read(&a->file, text, len, on_kv, a);
    // A request without its id cannot be answered: there is none.
    if (!a->id[0]) a->status = SyncAsk_None;
    BL_TRACE(BL_LOG_VERBOSE, "ask", "request read: %s", sync_ask_status_name(a->status));
}

size_t sync_ask_write(const SyncAsk *a, char *out, size_t cap)
{
    if (a->newer || !bl_kv_may_rewrite(&a->file, SYNC_ASK_SCHEMA)) return 0;
    const int n = snprintf(out, cap,
                           "schema=%u\nid=%s\nstatus=%s\nts=%llu\nanswered_ts=%llu\nday=%s\nminutes=%u\ngranted_min=%u\ntold=%d\n",
                           (unsigned)SYNC_ASK_SCHEMA, a->id, sync_ask_status_name(a->status), (unsigned long long)a->ts,
                           (unsigned long long)a->answered_ts, a->day, (unsigned)a->minutes, (unsigned)a->granted_min, a->told);
    if (n < 0 || (size_t)n >= cap) return 0;
    BlKvFile kept = a->file;
    kept.kept = (char *)a->kept;   // this struct's lines, even copied from another one
    return bl_kv_write_kept(&kept, out, cap, (size_t)n);
}

SyncAskBlock sync_ask_blocker(const SyncAsk *a, const SyncConf *conf, bool online, bool read_only, bool limited_today,
                              uint64_t now)
{
    if (!conf->time_requests) return SyncAskBlock_Disabled;
    if (a->newer) return SyncAskBlock_Newer;
    if (!conf->enabled || !online) return SyncAskBlock_LinkOff;
    if (conf->policy == SyncPolicy_Off) return SyncAskBlock_PolicyOff;
    if (!conf->remote_timer_writes) return SyncAskBlock_TimerWrites;
    if (read_only) return SyncAskBlock_ReadOnly;
    if (!limited_today) return SyncAskBlock_NoLimit;
    if (a->status == SyncAsk_Pending) return SyncAskBlock_Pending;
    if (!now) return SyncAskBlock_Clock;
    if ((a->status == SyncAsk_Declined || a->status == SyncAsk_Expired) && now >= a->answered_ts &&
        now - a->answered_ts < SYNC_ASK_COOLDOWN_S)
        return SyncAskBlock_Cooldown;
    return SyncAskBlock_None;
}

void sync_ask_make(SyncAsk *a, uint16_t minutes, uint64_t now, const char *day, uint64_t seed)
{
    uint32_t h = 2166136261u;
    const uint64_t mix[3] = { now, seed, a->changes };
    for (size_t i = 0; i < sizeof(mix); i++) h = (h ^ ((const uint8_t *)mix)[i]) * 16777619u;
    snprintf(a->id, sizeof(a->id), "%08x", (unsigned)h);
    a->status = SyncAsk_Pending;
    a->ts = now;
    a->answered_ts = 0;
    a->minutes = minutes;
    a->granted_min = 0;
    a->told = false;
    snprintf(a->day, sizeof(a->day), "%s", day ? day : "");
    a->changes++;
    BL_TRACE(BL_LOG_INFO, "ask", "%u min of more time asked", (unsigned)minutes);
}

static void answered(SyncAsk *a, SyncAskStatus status, uint64_t now)
{
    a->status = status;
    a->answered_ts = now;
    a->changes++;
}

bool sync_ask_tick(SyncAsk *a, bool enabled, uint64_t now, const char *day)
{
    if (a->status != SyncAsk_Pending) return false;
    const char *why = NULL;
    if (!enabled) why = "the requests are off";
    else if (now && now >= a->ts && now - a->ts >= SYNC_ASK_EXPIRE_S) why = "unanswered";
    else if (day && day[0] && a->day[0] && strcmp(day, a->day)) why = "another day";
    if (!why) return false;
    answered(a, SyncAsk_Expired, now);
    BL_TRACE(BL_LOG_INFO, "ask", "the request expired: %s", why);
    return true;
}

SyncReason sync_ask_match(const SyncAsk *a, const char *id)
{
    if (!id || !a->id[0] || strcmp(a->id, id)) return SyncReason_NoRequest;
    if (a->status == SyncAsk_Expired) return SyncReason_Expired;
    return a->status == SyncAsk_Pending ? SyncReason_None : SyncReason_NoRequest;
}

bool sync_ask_grant(SyncAsk *a, uint16_t minutes, uint64_t now)
{
    if (a->status != SyncAsk_Pending) return false;
    a->granted_min = minutes;
    answered(a, SyncAsk_Granted, now);
    BL_TRACE(BL_LOG_INFO, "ask", "the request is granted: %u min", (unsigned)minutes);
    return true;
}

bool sync_ask_decline(SyncAsk *a, uint64_t now)
{
    if (a->status != SyncAsk_Pending) return false;
    answered(a, SyncAsk_Declined, now);
    BL_TRACE(BL_LOG_INFO, "ask", "the request is declined");
    return true;
}

void sync_ask_told(SyncAsk *a)
{
    a->told = true;
    a->changes++;
}

size_t sync_ask_build(const SyncAsk *a, const char *source, char *out, size_t cap)
{
    if (a->status == SyncAsk_None || a->newer) return 0;
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_ASK_SCHEMA);
    bl_json_kstr(&j, "source", source ? source : "app");
    bl_json_kstr(&j, "id", a->id);
    bl_json_kint(&j, "ts", (int64_t)a->ts);
    bl_json_kint(&j, "expires_ts", (int64_t)(a->ts + SYNC_ASK_EXPIRE_S));
    bl_json_kint(&j, "minutes", a->minutes);
    bl_json_kstr(&j, "status", sync_ask_status_name(a->status));
    bl_json_kint(&j, "granted_min", a->granted_min);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}
