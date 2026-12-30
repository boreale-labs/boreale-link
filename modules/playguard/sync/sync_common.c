// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_json.h"

static const char *const STATUSES[] = { "off", "waiting", "ok", "degraded", "isolated" };
static const char *const HOWS[] = { "live", "away", "stale", "unknown" };

const char *sync_common_status_name(SyncCommonStatus s)
{
    return (unsigned)s < sizeof(STATUSES) / sizeof(STATUSES[0]) ? STATUSES[s] : "";
}

const char *sync_common_how_name(SyncCommonHow h)
{
    return (unsigned)h < sizeof(HOWS) / sizeof(HOWS[0]) ? HOWS[h] : "";
}

// ---- the agent's record ----

void sync_common_state_clear(SyncCommonState *s)
{
    s->date[0] = '\0';
    s->others_min = -1;
    s->lost_at_min = -1;
    bl_kv_file_init(&s->file, s->kept, sizeof(s->kept));
}

static bool date_ok(const char *d)
{
    if (!d || strlen(d) != 10) return false;
    for (int i = 0; i < 10; i++) {
        const bool dash = i == 4 || i == 7;
        if (dash ? d[i] != '-' : (d[i] < '0' || d[i] > '9')) return false;
    }
    return true;
}

static int32_t minutes_of(const char *value)
{
    char *end;
    const long v = strtol(value, &end, 10);
    return end != value && *end == '\0' && v >= 0 && v <= 100000 ? (int32_t)v : -1;
}

static void state_on_kv(void *ctx, const char *key, const char *value)
{
    SyncCommonState *s = ctx;
    if (!strcmp(key, "date")) {
        if (date_ok(value)) memcpy(s->date, value, 11);
    } else if (!strcmp(key, "others")) {
        s->others_min = minutes_of(value);
    } else if (!strcmp(key, "lost_at")) {
        s->lost_at_min = minutes_of(value);
    } else {
        bl_kv_keep(&s->file, key, value);
    }
}

void sync_common_state_parse(SyncCommonState *s, const char *text, size_t len)
{
    sync_common_state_clear(s);
    bl_kv_read(&s->file, text, len, state_on_kv, s);
    // A record from a newer schema is not ours to act on; one without its day says nothing.
    if (s->file.schema > SYNC_COMMON_STATE_SCHEMA || !s->date[0]) {
        s->date[0] = '\0';
        s->others_min = -1;
        s->lost_at_min = -1;
    }
}

bool sync_common_state_may_write(const SyncCommonState *s)
{
    return bl_kv_may_rewrite(&s->file, SYNC_COMMON_STATE_SCHEMA);
}

size_t sync_common_state_write(const SyncCommonState *s, char *out, size_t cap)
{
    if (!sync_common_state_may_write(s)) return 0;
    int n = snprintf(out, cap, "schema=%u\n", SYNC_COMMON_STATE_SCHEMA);
    if (n <= 0 || (size_t)n >= cap) return 0;
    size_t at = (size_t)n;
    if (s->date[0]) {
        n = snprintf(out + at, cap - at, "date=%s\n", s->date);
        if (n <= 0 || (size_t)n >= cap - at) return 0;
        at += (size_t)n;
        if (s->others_min >= 0) {
            n = snprintf(out + at, cap - at, "others=%d\n", (int)s->others_min);
            if (n <= 0 || (size_t)n >= cap - at) return 0;
            at += (size_t)n;
        }
        if (s->lost_at_min >= 0) {
            n = snprintf(out + at, cap - at, "lost_at=%d\n", (int)s->lost_at_min);
            if (n <= 0 || (size_t)n >= cap - at) return 0;
            at += (size_t)n;
        }
    }
    return bl_kv_write_kept(&s->file, out, cap, at);
}

// ---- the plan ----

static uint16_t clamp_limit(int32_t quota, int32_t others)
{
    const int32_t v = quota - others;
    return (uint16_t)(v < 0 ? 0 : v > quota ? quota : v);
}

// The settings in effect: what the group shares today (the day's limit, the
// agent gives it), and this console's group settings, made stricter by a
// linked member of the same group at the same revision that says otherwise.
static void settings(const SyncCommonInput *in, const char *date, SyncCommonPlan *out)
{
    const SyncGroup *g = in->group;
    const SyncGroupPeers *p = in->peers;
    out->quota_min = in->limit_ok ? in->limit_min : 0;
    out->conflict = in->limit_ok && in->limit_differs;
    out->extra_min = sync_group_extra(g, date);
    out->offline_cap_min = sync_group_offline_cap(g);
    out->reserved_min = g->reserved_min;
    for (size_t i = 0; p && i < g->n_members; i++) {
        if (g->members[i].state != SyncMember_Linked) continue;
        const SyncGroupPeer *q = sync_group_peer(p, g->members[i].id);
        if (!q || !q->card || strcmp(q->group.id, g->id) || q->group.rev != g->rev) continue;
        const uint16_t cap = sync_group_offline_cap(&q->group);
        const uint16_t extra = sync_group_extra(&q->group, date);
        if (cap == sync_group_offline_cap(g) && q->group.reserved_min == g->reserved_min && extra == sync_group_extra(g, date)) continue;
        out->conflict = true;
        if (cap < out->offline_cap_min) out->offline_cap_min = cap;
        if (q->group.reserved_min > out->reserved_min) out->reserved_min = q->group.reserved_min;
        if (extra < out->extra_min) out->extra_min = extra;
    }
}

// What the linked members count for, each in `out->members`. Returns their sum.
static int32_t members(const SyncCommonInput *in, SyncCommonPlan *out, bool *all_live)
{
    const SyncGroup *g = in->group;
    int32_t sum = 0;
    *all_live = true;
    for (size_t i = 0; i < g->n_members; i++) {
        if (g->members[i].state != SyncMember_Linked) continue;
        SyncCommonMember *m = &out->members[out->n_members++];
        memset(m, 0, sizeof(*m));
        snprintf(m->id, sizeof(m->id), "%s", g->members[i].id);
        const SyncGroupPeer *q = in->peers ? sync_group_peer(in->peers, m->id) : NULL;
        m->online = q ? q->online : -1;
        m->used_min = -1;
        const bool today = q && q->state_ok && q->local_date[0] && !strcmp(q->local_date, in->date);
        if (today) m->used_min = q->spent_min >= 0 ? q->spent_min : q->used_min >= 0 ? q->used_min : q->activity_min;
        // Away: said offline, or nothing said of it, for longer than a network takes to come back.
        const bool here = q && q->online == 1;
        const bool lost = !here && (!q || !q->online_at_ms || in->now_ms - q->online_at_ms >= SYNC_COMMON_GRACE_MS);
        if (lost) {
            m->how = SyncCommonHow_Away;
            m->buffer_min = out->offline_cap_min;
        } else if (today && m->used_min >= 0) {
            m->how = SyncCommonHow_Live;   // here, or gone for a moment only
        } else {
            m->how = q && q->state_ok && !today ? SyncCommonHow_Stale : SyncCommonHow_Unknown;
        }
        m->counted_min = (m->used_min > 0 ? m->used_min : 0) + m->buffer_min;
        sum += m->counted_min;
        if (m->how != SyncCommonHow_Live) *all_live = false;
    }
    return sum;
}

bool sync_common_plan(const SyncCommonInput *in, SyncCommonState *st, SyncCommonPlan *out)
{
    memset(out, 0, sizeof(*out));
    out->own_min = out->others_min = out->played_min = out->left_min = -1;
    const SyncCommonState was = *st;
    const SyncGroup *g = in->group;
    const bool dated = date_ok(in->date);
    if (g && g->valid && sync_group_active(g)) settings(in, dated ? in->date : NULL, out);
    if (!g || !g->valid || !sync_group_active(g) || !in->limit_ok) {
        // No common time: nothing to remember.
        out->status = SyncCommon_Off;
        out->extra_min = 0;
        out->conflict = false;
        st->date[0] = '\0';
        st->others_min = st->lost_at_min = -1;
        return strcmp(was.date, st->date) || was.others_min != st->others_min || was.lost_at_min != st->lost_at_min;
    }
    if (in->spent_ok) out->own_min = (int32_t)(in->spent_s / 60);
    bool all_live = true;
    const int32_t live = dated ? members(in, out, &all_live) + out->reserved_min : 0;
    if (!dated) {
        // The day cannot be told: whose play time is today's is not known. Nothing is lowered.
        out->status = SyncCommon_Waiting;
        out->n_members = 0;
        return false;
    }
    // A new day: yesterday's record says nothing of it.
    if (strcmp(st->date, in->date)) {
        memcpy(st->date, in->date, 11);
        st->others_min = -1;
        st->lost_at_min = -1;
    }
    const uint64_t since = in->now_ms >= in->link_at_ms ? in->now_ms - in->link_at_ms : 0;
    if (in->link && since >= SYNC_COMMON_SETTLE_MS) {
        out->status = all_live ? SyncCommon_Ok : SyncCommon_Degraded;
        out->others_min = live;
        st->others_min = live;
        st->lost_at_min = -1;
    } else {
        // Not joined (or only just): what the members tell now is not to be
        // trusted, the last sum known for today stands.
        for (size_t i = 0; i < out->n_members; i++) {
            out->members[i].online = -1;
            out->members[i].buffer_min = 0;
            out->members[i].counted_min = out->members[i].used_min > 0 ? out->members[i].used_min : 0;
            if (out->members[i].how == SyncCommonHow_Away) out->members[i].how = out->members[i].used_min >= 0 ? SyncCommonHow_Live : SyncCommonHow_Unknown;
        }
        if (!in->link && st->lost_at_min < 0 && out->own_min >= 0) st->lost_at_min = out->own_min;   // what it had played when the link went
        // (Kept while the link is only just back: a link that comes and goes gives the buffer once.)
        const bool isolated = !in->link && since >= SYNC_COMMON_GRACE_MS;
        out->status = isolated ? SyncCommon_Isolated : SyncCommon_Waiting;
        // Alone for a whole new day: only the reserved part is known to be gone.
        out->others_min = st->others_min >= 0 ? st->others_min : isolated ? (int32_t)out->reserved_min : -1;
    }
    if (out->others_min >= 0) {
        out->apply = true;
        // Extra time given to the group today raises what it shares, once for all its consoles.
        const int32_t shared = (int32_t)out->quota_min + out->extra_min;
        out->limit_min = clamp_limit(shared > SYNC_GROUP_QUOTA_MAX ? SYNC_GROUP_QUOTA_MAX : shared, out->others_min);
        if (out->status == SyncCommon_Isolated && st->lost_at_min >= 0) {
            const int32_t alone = st->lost_at_min + out->offline_cap_min;
            if (alone < out->limit_min) out->limit_min = (uint16_t)alone;
        }
        if (out->own_min >= 0) {
            out->played_min = out->own_min + out->others_min;
            out->left_min = out->limit_min > out->own_min ? out->limit_min - out->own_min : 0;
        }
    }
    return strcmp(was.date, st->date) || was.others_min != st->others_min || was.lost_at_min != st->lost_at_min;
}

size_t sync_common_build(const SyncCommonPlan *plan, const SyncGroup *group, const char *date, char *out, size_t cap)
{
    const bool on = plan->status != SyncCommon_Off;
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_COMMON_SCHEMA);
    bl_json_kstr_or_null(&j, "group", group && group->valid && group->id[0] ? group->id : NULL);
    bl_json_kbool(&j, "active", on);
    bl_json_kstr(&j, "status", sync_common_status_name(plan->status));
    bl_json_kstr_or_null(&j, "local_date", date_ok(date) ? date : NULL);
    bl_json_kint_or_null(&j, "quota_min", on, plan->quota_min);
    bl_json_kint_or_null(&j, "offline_cap_min", on, plan->offline_cap_min);
    bl_json_kint_or_null(&j, "reserved_min", on, plan->reserved_min);
    bl_json_kint_or_null(&j, "extra_min", on, plan->extra_min);
    bl_json_kbool(&j, "conflict", plan->conflict);
    bl_json_kbool(&j, "applied", plan->apply);
    bl_json_kint_or_null(&j, "limit_min", plan->apply, plan->limit_min);
    bl_json_kint_or_null(&j, "own_min", on && plan->own_min >= 0, plan->own_min);
    bl_json_kint_or_null(&j, "others_min", on && plan->others_min >= 0, plan->others_min);
    bl_json_kint_or_null(&j, "played_min", on && plan->played_min >= 0, plan->played_min);
    bl_json_kint_or_null(&j, "left_min", on && plan->left_min >= 0, plan->left_min);
    bl_json_key(&j, "members");
    bl_json_arr(&j);
    for (size_t i = 0; on && i < plan->n_members; i++) {
        const SyncCommonMember *m = &plan->members[i];
        bl_json_obj(&j);
        bl_json_kstr(&j, "id", m->id);
        bl_json_kbool_or_null(&j, "online", m->online >= 0, m->online == 1);
        bl_json_kstr(&j, "how", sync_common_how_name(m->how));
        bl_json_kint_or_null(&j, "used_min", m->used_min >= 0, m->used_min);
        bl_json_kint(&j, "buffer_min", m->buffer_min);
        bl_json_kint(&j, "counted_min", m->counted_min);
        bl_json_obj_end(&j);
    }
    bl_json_arr_end(&j);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}
