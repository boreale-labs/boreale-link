// sync_time: see the header.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_time.h"

#include <string.h>

void sync_time_clear(SyncTime *t)
{
    memset(t, 0, sizeof(*t));
    t->bed = -1;
    t->bed_end = SYNC_TIME_END_UNKNOWN;
    for (int d = 0; d < 7; d++) t->bed_day_end[d] = SYNC_TIME_END_UNKNOWN;
    t->warn_only = -1;
    t->alarm_off = -1;
}

bool sync_time_bed_day(const SyncTime *t, int d, bool *on, uint16_t *start, uint16_t *end)
{
    if (t->bed < 0 || d < 0 || d > 6) return false;
    const bool by_day = t->bed == SYNC_TIME_BED_BY_DAY;
    *on = by_day ? (t->bed_days_on >> d) & 1u : t->bed == 1;
    *start = !*on ? 0 : by_day ? t->bed_day_start[d] : t->bed_start;
    *end = !*on ? SYNC_TIME_END_UNKNOWN : by_day ? t->bed_day_end[d] : t->bed_end;
    return true;
}

void sync_time_set_bed_days(SyncTime *t, uint8_t on, const uint16_t start[7], const uint16_t end[7])
{
    on &= 0x7F;
    // One entry may be written over the arrays it is read from: copies first.
    uint16_t s[7], e[7];
    memcpy(s, start, sizeof(s));
    memcpy(e, end, sizeof(e));
    bool uniform = on == 0x7F;
    for (int d = 1; uniform && d < 7; d++) uniform = s[d] == s[0] && e[d] == e[0];
    t->bed = !on ? 0 : uniform ? 1 : SYNC_TIME_BED_BY_DAY;
    t->bed_start = uniform ? s[0] : 0;
    t->bed_end = uniform ? e[0] : SYNC_TIME_END_UNKNOWN;
    t->bed_days_on = t->bed == SYNC_TIME_BED_BY_DAY ? on : 0;
    for (int d = 0; d < 7; d++) {
        const bool day = t->bed == SYNC_TIME_BED_BY_DAY && (on >> d) & 1u;
        t->bed_day_start[d] = day ? s[d] : 0;
        t->bed_day_end[d] = day ? e[d] : SYNC_TIME_END_UNKNOWN;
    }
}

static bool is_null(const char *text, const BlJTok *t)
{
    return t->type == BlJ_Prim && t->end - t->start == 4 && !memcmp(text + t->start, "null", 4);
}

static bool minutes(const char *text, const BlJTok *t, int64_t max, uint16_t *out)
{
    int64_t v;
    if (!bl_jread_int(text, t, &v) || v < 0 || v > max) return false;
    *out = (uint16_t)v;
    return true;
}

// The seven entries of `bed_days`: null, or [start, end] (end may be null).
static bool read_bed_days(SyncTime *r, const char *text, const BlJTok *t, int n, int val)
{
    if (t[val].type != BlJ_Arr || t[val].size != 7) return false;
    uint8_t on = 0;
    uint16_t start[7], end[7];
    for (int e = val + 1, d = 0; d < 7; d++, e = bl_jread_skip(t, n, e)) {
        start[d] = 0;
        end[d] = SYNC_TIME_END_UNKNOWN;
        if (e >= n) return false;
        if (is_null(text, &t[e])) continue;
        if (t[e].type != BlJ_Arr || t[e].size != 2 || e + 2 >= n || !minutes(text, &t[e + 1], 1439, &start[d])) return false;
        if (!is_null(text, &t[e + 2]) && !minutes(text, &t[e + 2], 1439, &end[d])) return false;
        on |= (uint8_t)(1u << d);
    }
    sync_time_set_bed_days(r, on, start, end);
    return true;
}

void sync_time_read(SyncTime *out, const char *text, const BlJTok *t, int n, int obj)
{
    sync_time_clear(out);
    if (obj < 0 || obj >= n || t[obj].type != BlJ_Obj) return;
    SyncTime r;
    sync_time_clear(&r);
    r.week_first_day = 1;
    bool days = false, bad = false;
    for (int i = obj + 1, k = 0; k < t[obj].size && i + 1 < n; k++) {
        const int key = i, val = i + 1;
        int64_t v;
        if (bl_jread_eq(text, &t[key], "rev")) {
            if (bl_jread_int(text, &t[val], &v) && v >= 0 && v <= 0x7FFFFFFF) r.rev = (uint32_t)v;
            else bad = true;
        } else if (bl_jread_eq(text, &t[key], "days")) {
            days = t[val].type == BlJ_Arr && t[val].size == 7;
            for (int e = val + 1, d = 0; days && d < 7; d++, e = bl_jread_skip(t, n, e))
                days = e < n && minutes(text, &t[e], SYNC_TIME_NOLIMIT, &r.days[d]);
        } else if (bl_jread_eq(text, &t[key], "week_budget_min")) {
            if (!minutes(text, &t[val], SYNC_TIME_BUDGET_MAX, &r.week_budget_min)) bad = true;
        } else if (bl_jread_eq(text, &t[key], "week_first_day")) {
            if (bl_jread_int(text, &t[val], &v) && v >= 0 && v <= 6) r.week_first_day = (uint8_t)v;
            else bad = true;
        } else if (bl_jread_eq(text, &t[key], "breaks") && t[val].type == BlJ_Obj) {
            bool i_ok = false, p_ok = false;
            for (int e = val + 1, c = 0; c < t[val].size && e + 1 < n; c++, e = bl_jread_skip(t, n, e + 1)) {
                if (bl_jread_eq(text, &t[e], "interval")) i_ok = minutes(text, &t[e + 1], 1440, &r.break_interval_min);
                else if (bl_jread_eq(text, &t[e], "pause")) p_ok = minutes(text, &t[e + 1], 1440, &r.break_pause_min);
            }
            // Pauses this version cannot use are no pauses, as rules.json's are.
            r.breaks = i_ok && p_ok && r.break_pause_min >= 1 && r.break_pause_min < r.break_interval_min;
            if (!r.breaks) r.break_interval_min = r.break_pause_min = 0;
        } else if (bl_jread_eq(text, &t[key], "bedtime") && t[val].type == BlJ_Obj) {
            bool on = false, on_ok = false, s_ok = false;
            uint16_t start = 0, end = SYNC_TIME_END_UNKNOWN;
            for (int e = val + 1, c = 0; c < t[val].size && e + 1 < n; c++, e = bl_jread_skip(t, n, e + 1)) {
                if (bl_jread_eq(text, &t[e], "on")) on_ok = bl_jread_bool(text, &t[e + 1], &on);
                else if (bl_jread_eq(text, &t[e], "start")) s_ok = minutes(text, &t[e + 1], 1439, &start);
                else if (bl_jread_eq(text, &t[e], "end") && !is_null(text, &t[e + 1]) && !minutes(text, &t[e + 1], 1439, &end))
                    end = SYNC_TIME_END_UNKNOWN;
            }
            // A bedtime that cannot be read is one not told.
            if (on_ok && !on) {
                r.bed = 0;
            } else if (on_ok && s_ok) {
                r.bed = 1;
                r.bed_start = start;
                r.bed_end = end;
            }
        } else if (bl_jread_eq(text, &t[key], "bed_days")) {
            SyncTime d = r;
            if (read_bed_days(&d, text, t, n, val)) r = d;
        } else if (bl_jread_eq(text, &t[key], "warn_only")) {
            bool b = false;
            if (bl_jread_bool(text, &t[val], &b)) r.warn_only = b;
        } else if (bl_jread_eq(text, &t[key], "alarm_off")) {
            bool b = false;
            if (bl_jread_bool(text, &t[val], &b)) r.alarm_off = b;
        }
        i = bl_jread_skip(t, n, val);
    }
    if (!days || bad) return;
    *out = r;
    out->set = true;
}

void sync_time_put(BlJson *j, const SyncTime *t)
{
    bl_json_obj(j);
    bl_json_kint(j, "rev", t->rev);
    bl_json_key(j, "days");
    bl_json_arr(j);
    for (int d = 0; d < 7; d++) bl_json_int(j, t->days[d]);
    bl_json_arr_end(j);
    bl_json_kint(j, "week_budget_min", t->week_budget_min);
    bl_json_kint(j, "week_first_day", t->week_first_day);
    bl_json_key(j, "breaks");
    if (t->breaks) {
        bl_json_obj(j);
        bl_json_kint(j, "interval", t->break_interval_min);
        bl_json_kint(j, "pause", t->break_pause_min);
        bl_json_obj_end(j);
    } else {
        bl_json_null(j);
    }
    bl_json_key(j, "bedtime");
    if (t->bed < 0 || t->bed == SYNC_TIME_BED_BY_DAY) {
        bl_json_null(j);
    } else {
        bl_json_obj(j);
        bl_json_kbool(j, "on", t->bed == 1);
        if (t->bed == 1) {
            bl_json_kint(j, "start", t->bed_start);
            bl_json_kint_or_null(j, "end", t->bed_end != SYNC_TIME_END_UNKNOWN, t->bed_end);
        }
        bl_json_obj_end(j);
    }
    if (t->bed == SYNC_TIME_BED_BY_DAY) {
        bl_json_key(j, "bed_days");
        bl_json_arr(j);
        for (int d = 0; d < 7; d++) {
            if (!((t->bed_days_on >> d) & 1u)) {
                bl_json_null(j);
                continue;
            }
            bl_json_arr(j);
            bl_json_int(j, t->bed_day_start[d]);
            if (t->bed_day_end[d] != SYNC_TIME_END_UNKNOWN) bl_json_int(j, t->bed_day_end[d]);
            else bl_json_null(j);
            bl_json_arr_end(j);
        }
        bl_json_arr_end(j);
    }
    if (t->warn_only >= 0) bl_json_kbool(j, "warn_only", t->warn_only == 1);
    if (t->alarm_off >= 0) bl_json_kbool(j, "alarm_off", t->alarm_off == 1);
    bl_json_obj_end(j);
}

bool sync_time_same(const SyncTime *a, const SyncTime *b)
{
    if (!a->set || !b->set) return false;
    if (memcmp(a->days, b->days, sizeof(a->days)) || a->week_budget_min != b->week_budget_min) return false;
    // The first day of the week only matters to a weekly limit.
    if (a->week_budget_min && a->week_first_day != b->week_first_day) return false;
    if (a->breaks != b->breaks) return false;
    if (a->breaks && (a->break_interval_min != b->break_interval_min || a->break_pause_min != b->break_pause_min)) return false;
    if (a->warn_only >= 0 && b->warn_only >= 0 && a->warn_only != b->warn_only) return false;
    if (a->alarm_off >= 0 && b->alarm_off >= 0 && a->alarm_off != b->alarm_off) return false;
    for (int d = 0; d < 7; d++) {
        bool a_on, b_on;
        uint16_t as, ae, bs, be;
        if (!sync_time_bed_day(a, d, &a_on, &as, &ae) || !sync_time_bed_day(b, d, &b_on, &bs, &be)) return true;
        if (a_on != b_on) return false;
        if (!a_on) continue;
        if (as != bs) return false;
        if (ae != SYNC_TIME_END_UNKNOWN && be != SYNC_TIME_END_UNKNOWN && ae != be) return false;
    }
    return true;
}

static void copy_bed(SyncTime *t, const SyncTime *from)
{
    t->bed = from->bed;
    t->bed_start = from->bed_start;
    t->bed_end = from->bed_end;
    t->bed_days_on = from->bed_days_on;
    memcpy(t->bed_day_start, from->bed_day_start, sizeof(t->bed_day_start));
    memcpy(t->bed_day_end, from->bed_day_end, sizeof(t->bed_day_end));
}

void sync_time_fill(SyncTime *t, const SyncTime *from)
{
    if (!from->set) return;
    if (t->bed < 0) {
        copy_bed(t, from);
    } else if (from->bed > 0) {
        uint8_t on = 0;
        uint16_t start[7], end[7];
        for (int d = 0; d < 7; d++) {
            bool t_on = false, f_on = false;
            uint16_t fs = 0, fe = SYNC_TIME_END_UNKNOWN;
            sync_time_bed_day(t, d, &t_on, &start[d], &end[d]);
            sync_time_bed_day(from, d, &f_on, &fs, &fe);
            if (t_on) on |= (uint8_t)(1u << d);
            if (t_on && f_on && end[d] == SYNC_TIME_END_UNKNOWN) end[d] = fe;
        }
        sync_time_set_bed_days(t, on, start, end);
    }
    if (t->warn_only < 0) t->warn_only = from->warn_only;
    if (t->alarm_off < 0) t->alarm_off = from->alarm_off;
    if (!t->week_budget_min) t->week_first_day = from->week_first_day;
}

// A time of the evening, the night or the morning, in the order a night goes:
// noon first, the next noon last.
static unsigned night(uint16_t minute)
{
    return ((unsigned)minute + 720u) % 1440u;
}

void sync_time_stricter(SyncTime *a, const SyncTime *b)
{
    if (!a->set || !b->set) return;
    for (int d = 0; d < 7; d++)
        if (b->days[d] < a->days[d]) a->days[d] = b->days[d];
    if (b->week_budget_min && (!a->week_budget_min || b->week_budget_min < a->week_budget_min)) {
        a->week_budget_min = b->week_budget_min;
        a->week_first_day = b->week_first_day;
    } else if (b->week_budget_min == a->week_budget_min && b->week_first_day < a->week_first_day) {
        a->week_first_day = b->week_first_day;   // nothing is stricter: the same one on every console
    }
    // The pauses that come sooner; as soon, the longer rest.
    if (b->breaks && (!a->breaks || b->break_interval_min < a->break_interval_min ||
                      (b->break_interval_min == a->break_interval_min && b->break_pause_min > a->break_pause_min))) {
        a->breaks = true;
        a->break_interval_min = b->break_interval_min;
        a->break_pause_min = b->break_pause_min;
    }
    if (a->bed < 0) {
        copy_bed(a, b);
    } else if (b->bed > 0) {
        uint8_t on = 0;
        uint16_t start[7], end[7];
        for (int d = 0; d < 7; d++) {
            bool a_on = false, b_on = false;
            uint16_t bs = 0, be = SYNC_TIME_END_UNKNOWN;
            sync_time_bed_day(a, d, &a_on, &start[d], &end[d]);
            sync_time_bed_day(b, d, &b_on, &bs, &be);
            if (b_on && !a_on) {
                start[d] = bs;
                end[d] = be;
            } else if (a_on && b_on) {
                if (night(bs) < night(start[d])) start[d] = bs;
                if (end[d] == SYNC_TIME_END_UNKNOWN) end[d] = be;
                else if (be != SYNC_TIME_END_UNKNOWN && night(be) > night(end[d])) end[d] = be;
            }
            if (a_on || b_on) on |= (uint8_t)(1u << d);
        }
        sync_time_set_bed_days(a, on, start, end);
    }
    // The software suspended is the stricter; the pauses need a warning only.
    if (b->warn_only >= 0) {
        if (a->warn_only < 0) a->warn_only = b->warn_only;
        else if (a->breaks) a->warn_only = a->warn_only || b->warn_only;
        else a->warn_only = a->warn_only && b->warn_only;
    }
    if (b->alarm_off >= 0) a->alarm_off = a->alarm_off < 0 ? b->alarm_off : a->alarm_off && b->alarm_off;
}

// ---- the record ----

void sync_time_state_clear(SyncTimeState *s)
{
    memset(s, 0, sizeof(*s));
    sync_time_clear(&s->last);
}

void sync_time_state_parse(SyncTimeState *s, const char *text, size_t len)
{
    sync_time_state_clear(s);
    if (!text || !len) return;
    BlJTok t[SYNC_TIME_TOKENS];
    const int n = bl_jread_parse(text, len, t, SYNC_TIME_TOKENS);
    if (n < 1 || t[0].type != BlJ_Obj) return;
    int64_t schema = 0;
    int obj = -1;
    for (int i = 1, k = 0; k < t[0].size && i + 1 < n; k++) {
        if (bl_jread_eq(text, &t[i], "schema")) {
            if (!bl_jread_int(text, &t[i + 1], &schema)) return;
        } else if (bl_jread_eq(text, &t[i], "time")) {
            obj = i + 1;
        }
        i = bl_jread_skip(t, n, i + 1);
    }
    if (schema < 1) return;
    if (schema > SYNC_TIME_STATE_SCHEMA) {
        s->newer = true;
        return;
    }
    sync_time_read(&s->last, text, t, n, obj);
    s->known = s->last.set;
}

size_t sync_time_state_write(const SyncTimeState *s, char *out, size_t cap)
{
    if (s->newer || !s->known || !s->last.set) return 0;
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_TIME_STATE_SCHEMA);
    bl_json_key(&j, "time");
    sync_time_put(&j, &s->last);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

// ---- the plan ----

const char *sync_time_act_name(SyncTimeAct a)
{
    switch (a) {
    case SyncTimeAct_Tell:  return "tell";
    case SyncTimeAct_Take:  return "take";
    case SyncTimeAct_Merge: return "merge";
    default:                return "none";
    }
}

void sync_time_plan(const SyncTime *local, const SyncTimeState *st, const SyncTime *const *others, size_t n, bool asked,
                    SyncTimePlan *out)
{
    memset(out, 0, sizeof(*out));
    sync_time_clear(&out->set);
    out->from = -1;
    if (!local || !local->set) return;
    // The highest revision a linked console tells.
    int top = -1;
    for (size_t i = 0; i < n; i++)
        if (others[i] && others[i]->set && (top < 0 || others[i]->rev > others[top]->rev)) top = (int)i;
    const uint32_t top_rev = top >= 0 ? others[top]->rev : 0;
    const uint32_t mine = st && st->known ? st->last.rev : 0;
    const uint32_t above = (mine > top_rev ? mine : top_rev) + 1;

    if (asked) {   // the console that asked gives its settings to the one that joins
        out->act = SyncTimeAct_Tell;
        out->set = *local;
        out->set.rev = above;
        return;
    }
    if (!st || !st->known) {
        if (top >= 0 && top_rev > 0) {   // it joins a group that has its settings
            out->act = SyncTimeAct_Take;
            out->from = top;
            out->set = *others[top];
            sync_time_fill(&out->set, local);
            out->write = !sync_time_same(&out->set, local);
            return;
        }
        out->act = SyncTimeAct_Tell;   // nothing set in the group yet: its own, to start from
        out->set = *local;
        out->set.rev = 0;
        return;
    }
    if (top >= 0 && top_rev > mine) {
        out->act = SyncTimeAct_Take;
        out->from = top;
        out->set = *others[top];
        sync_time_fill(&out->set, local);
        out->write = !sync_time_same(&out->set, local);
        return;
    }
    if (!sync_time_same(local, &st->last)) {   // changed here: the last change, above every revision seen
        out->act = SyncTimeAct_Tell;
        out->set = *local;
        out->set.rev = above;
        return;
    }
    // The same revision, told differently: the stricter of each, on every console.
    bool differ = false;
    SyncTime merged = *local;
    for (size_t i = 0; i < n; i++) {
        if (!others[i] || !others[i]->set || others[i]->rev != mine || sync_time_same(others[i], local)) continue;
        differ = true;
        sync_time_stricter(&merged, others[i]);
    }
    if (!differ) {
        // What this console could not tell before and can now (the bedtime, its modes) is told, at the same revision.
        if (st->last.bed != local->bed || st->last.bed_end != local->bed_end || st->last.warn_only != local->warn_only ||
            st->last.alarm_off != local->alarm_off) {
            out->act = SyncTimeAct_Tell;
            out->set = *local;
            out->set.rev = mine;
        }
        return;
    }
    out->act = SyncTimeAct_Merge;
    out->set = merged;
    out->set.rev = above;
    out->write = !sync_time_same(&merged, local);
}

void sync_time_done(SyncTimeState *st, const SyncTimePlan *plan)
{
    if (plan->act == SyncTimeAct_None || !plan->set.set) return;
    st->last = plan->set;
    st->known = true;
}
