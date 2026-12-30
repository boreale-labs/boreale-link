// sync_records — what the agent and PlayGuard keep between runs about the
// changes they made (sync_exec.h), in the flat key=value form both read.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "bl_kv.h"
#include "sync_conf.h"
#include "sync_exec.h"

void sync_records_clear(SyncRecords *r)
{
    memset(r, 0, sizeof(*r));
    r->extra_weekday = -1;
}

size_t sync_records_write(const SyncRecords *r, char *out, size_t cap)
{
    char prev[64] = "";
    if (r->console_lock_prev_ok) {
        snprintf(prev, sizeof(prev), "%u,%u,%u,%u,%u,%u,%u", r->console_lock_prev[0], r->console_lock_prev[1],
                 r->console_lock_prev[2], r->console_lock_prev[3], r->console_lock_prev[4], r->console_lock_prev[5],
                 r->console_lock_prev[6]);
    }
    const int n = snprintf(out, cap,
                           "extra_weekday=%d\nextra_date=%s\nextra_base=%u\nextra_value=%u\n"
                           "console_lock=%d\nconsole_lock_prev=%s\nrelock_pending=%d\n",
                           r->extra_weekday, r->extra_date, r->extra_base, r->extra_value, r->console_lock, prev,
                           r->relock_pending);
    return n < 0 || (size_t)n >= cap ? 0 : (size_t)n;
}

// False: not a key of the records.
static bool take_record(SyncRecords *r, const char *key, const char *value)
{
    uint32_t u = 0;
    bool b = false;
    if (!strcmp(key, "extra_weekday")) {
        r->extra_weekday = (strcmp(value, "-1") && bl_parse_uint(value, 0, 6, &u)) ? (int8_t)u : (int8_t)-1;
    } else if (!strcmp(key, "extra_date")) {
        if (strlen(value) == 10) snprintf(r->extra_date, sizeof(r->extra_date), "%s", value);
    } else if (!strcmp(key, "extra_base")) {
        if (bl_parse_uint(value, 0, 0xFFFF, &u)) r->extra_base = (uint16_t)u;
    } else if (!strcmp(key, "extra_value")) {
        if (bl_parse_uint(value, 0, 0xFFFF, &u)) r->extra_value = (uint16_t)u;
    } else if (!strcmp(key, "console_lock")) {
        if (bl_parse_bool(value, &b)) r->console_lock = b;
    } else if (!strcmp(key, "console_lock_prev")) {
        uint16_t days[7];
        const char *p = value;
        int d = 0;
        for (; d < 7 && *p; d++) {
            char part[8];
            const char *comma = strchr(p, ',');
            const size_t n = comma ? (size_t)(comma - p) : strlen(p);
            if (n == 0 || n >= sizeof(part)) break;
            memcpy(part, p, n);
            part[n] = '\0';
            if (!bl_parse_uint(part, 0, 0xFFFF, &u)) break;
            days[d] = (uint16_t)u;
            p = comma ? comma + 1 : p + n;
        }
        r->console_lock_prev_ok = d == 7 && *p == '\0';
        if (r->console_lock_prev_ok) memcpy(r->console_lock_prev, days, sizeof(days));
    } else if (!strcmp(key, "relock_pending")) {
        if (bl_parse_bool(value, &b)) r->relock_pending = b;
    } else {
        return false;
    }
    return true;
}

static void on_record(void *ctx, const char *key, const char *value)
{
    take_record((SyncRecords *)ctx, key, value);
}

typedef struct {
    SyncRecords     *r;
    SyncRecordsFile *of;
} FileCtx;

static void on_file_record(void *ctx, const char *key, const char *value)
{
    FileCtx *c = (FileCtx *)ctx;
    if (take_record(c->r, key, value)) return;
    if (!strcmp(key, "nro_save")) bl_parse_uint(value, 0, UINT32_MAX, &c->of->nro_save);
    else bl_kv_keep(&c->of->file, key, value);
}

void sync_records_parse(SyncRecords *r, const char *text, size_t len)
{
    sync_records_clear(r);
    // A newer schema: its values may mean something else.
    if (bl_kv_schema(text, len) != SYNC_RECORDS_SCHEMA) return;
    bl_kv_each(text, len, on_record, r);
    // A record without its date is no record.
    if (r->extra_weekday >= 0 && strlen(r->extra_date) != 10) r->extra_weekday = -1;
}

void sync_records_file_parse(SyncRecordsFile *f, SyncRecords *r, const char *text, size_t len)
{
    sync_records_clear(r);
    bl_kv_file_init(&f->file, f->kept, sizeof(f->kept));
    f->nro_save = 0;
    FileCtx c = { r, f };
    bl_kv_read(&f->file, text, len, on_file_record, &c);
    if (!bl_kv_may_rewrite(&f->file, SYNC_RECORDS_SCHEMA)) sync_records_clear(r);
    if (r->extra_weekday >= 0 && strlen(r->extra_date) != 10) r->extra_weekday = -1;
}

size_t sync_records_file_write(const SyncRecordsFile *f, const SyncRecords *r, char *out, size_t cap)
{
    if (!bl_kv_may_rewrite(&f->file, SYNC_RECORDS_SCHEMA)) return 0;
    const int n = f->nro_save ? snprintf(out, cap, "schema=%u\nnro_save=%u\n", SYNC_RECORDS_SCHEMA, (unsigned)f->nro_save)
                              : snprintf(out, cap, "schema=%u\n", SYNC_RECORDS_SCHEMA);
    if (n <= 0 || (size_t)n >= cap) return 0;
    const size_t m = sync_records_write(r, out + n, cap - (size_t)n);
    return m ? bl_kv_write_kept(&f->file, out, cap, (size_t)n + m) : 0;
}

static void on_save(void *ctx, const char *key, const char *value)
{
    if (!strcmp(key, "save")) bl_parse_uint(value, 0, UINT32_MAX, (uint32_t *)ctx);
}

uint32_t sync_records_save(const char *text, size_t len)
{
    uint32_t save = 0;
    bl_kv_each(text, len, on_save, &save);
    return save;
}

bool sync_records_agent_newer(uint32_t save, uint32_t nro_save, bool by_time)
{
    return save && nro_save ? save == nro_save : by_time;
}


// ---- sync/bedtime_off.txt ----

static void on_bedtime(void *ctx, const char *key, const char *value)
{
    SyncBedtime *b = (SyncBedtime *)ctx;
    if (strcmp(key, "bedtime")) {
        bl_kv_keep(&b->file, key, value);
        return;
    }
    unsigned d, h, m, eh, em;
    char more;
    b->off = sscanf(value, "%u,%u,%u,%u,%u%c", &d, &h, &m, &eh, &em, &more) == 5 && d < 7 && h < 24 && m < 60 &&
             eh < 24 && em < 60;
    if (!b->off) return;
    b->weekday = (uint8_t)d;
    b->hour = (uint8_t)h;
    b->minute = (uint8_t)m;
    b->end_hour = (uint8_t)eh;
    b->end_minute = (uint8_t)em;
}

void sync_bedtime_parse(SyncBedtime *b, const char *text, size_t len)
{
    memset(b, 0, sizeof(*b));
    bl_kv_file_init(&b->file, b->kept, sizeof(b->kept));
    if (!text || !len) return;
    bl_kv_read(&b->file, text, len, on_bedtime, b);
    if (!bl_kv_may_rewrite(&b->file, SYNC_BEDTIME_SCHEMA)) b->off = false;
}

size_t sync_bedtime_write(const SyncBedtime *b, char *out, size_t cap)
{
    if (!bl_kv_may_rewrite(&b->file, SYNC_BEDTIME_SCHEMA)) return 0;
    const int n = b->off ? snprintf(out, cap, "schema=%u\nbedtime=%u,%u,%u,%u,%u\n", SYNC_BEDTIME_SCHEMA, b->weekday,
                                    b->hour, b->minute, b->end_hour, b->end_minute)
                         : snprintf(out, cap, "schema=%u\n", SYNC_BEDTIME_SCHEMA);
    return n <= 0 || (size_t)n >= cap ? 0 : bl_kv_write_kept(&b->file, out, cap, (size_t)n);
}

void sync_outcome_init(SyncOutcome *o)
{
    memset(o, 0, sizeof(*o));
    o->console_lock_after = -1;
    o->source = "remote";
}
