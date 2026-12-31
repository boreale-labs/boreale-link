// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_grants.h"

#include <stdio.h>
#include <string.h>

#include "bl_json.h"

void bl_identity_program(uint64_t program_id, char out[BL_IDENTITY_MAX])
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 0; i < 16; i++) out[i] = hex[(program_id >> (60 - 4 * i)) & 0xF];
    out[16] = '\0';
}

// A string that fits whole in `out`, "" otherwise: a cut name would be another one.
static void str_of(const char *text, const BlJTok *t, char *out, size_t cap)
{
    char tmp[BL_APP_NAME_MAX + 8];
    out[0] = '\0';
    if (!bl_jread_str(text, t, tmp, sizeof(tmp))) return;
    const size_t n = strlen(tmp);
    if (n < cap) memcpy(out, tmp, n + 1);
}

// The value of `key` in the object at `obj`, -1 when it has none.
static int member(const char *text, const BlJTok *t, int n, int obj, const char *key)
{
    for (int i = obj + 1, k = 0; k < t[obj].size; k++) {
        if (bl_jread_eq(text, &t[i], key)) return i + 1;
        i = bl_jread_skip(t, n, i + 1);
    }
    return -1;
}

// The document's tokens and schema.
static BlGrantsRead open_document(const char *text, size_t len, BlJTok *t, int cap, int64_t mine, int *n)
{
    *n = text ? bl_jread_parse(text, len, t, cap) : -1;
    if (*n < 1 || t[0].type != BlJ_Obj) return BlGrantsRead_Bad;
    const int at = member(text, t, *n, 0, "schema");
    int64_t schema = 1;
    if (at >= 0 && (!bl_jread_int(text, &t[at], &schema) || schema < 1)) return BlGrantsRead_Bad;
    return schema > mine ? BlGrantsRead_Newer : BlGrantsRead_Ok;
}

static void read_grant(const char *text, const BlJTok *t, int n, int obj, BlGrant *g, bool *decided)
{
    int at = member(text, t, n, obj, "allowed");
    *decided = at >= 0 && bl_jread_bool(text, &t[at], &g->allowed);
    if ((at = member(text, t, n, obj, "publish")) >= 0 && !bl_jread_bool(text, &t[at], &g->publish)) g->publish = false;
    if ((at = member(text, t, n, obj, "orders")) >= 0 && !bl_jread_bool(text, &t[at], &g->orders)) g->orders = false;
    at = member(text, t, n, obj, "programs");
    if (at < 0 || t[at].type != BlJ_Arr) return;
    for (int i = at + 1, k = 0; k < t[at].size && g->n_programs < BL_GRANT_PROGRAMS; k++) {
        str_of(text, &t[i], g->programs[g->n_programs], BL_IDENTITY_MAX);
        if (g->programs[g->n_programs][0]) g->n_programs++;
        i = bl_jread_skip(t, n, i);
    }
}

BlGrantsRead bl_grants_parse(BlGrants *g, const char *text, size_t len, BlJTok *t, int cap)
{
    memset(g, 0, sizeof(*g));
    int n = 0;
    const BlGrantsRead read = open_document(text, len, t, cap, BL_GRANTS_SCHEMA, &n);
    if (read != BlGrantsRead_Ok) return read;
    const int apps = member(text, t, n, 0, "apps");
    if (apps < 0 || t[apps].type != BlJ_Obj) return BlGrantsRead_Bad;
    for (int i = apps + 1, k = 0; k < t[apps].size && g->count < BL_GRANTS_MAX; k++) {
        BlGrant one;
        memset(&one, 0, sizeof(one));
        str_of(text, &t[i], one.module, sizeof(one.module));
        bool decided = false;
        if (bl_app_module_valid(one.module) && t[i + 1].type == BlJ_Obj) read_grant(text, t, n, i + 1, &one, &decided);
        if (decided && !bl_grants_find(g, one.module)) g->items[g->count++] = one;
        i = bl_jread_skip(t, n, i + 1);
    }
    return BlGrantsRead_Ok;
}

const BlGrant *bl_grants_find(const BlGrants *g, const char *module)
{
    for (size_t i = 0; i < g->count; i++)
        if (!strcmp(g->items[i].module, module)) return &g->items[i];
    return NULL;
}

bool bl_grant_has_program(const BlGrant *grant, const char *identity)
{
    for (int i = 0; i < grant->n_programs; i++)
        if (!strcmp(grant->programs[i], identity)) return true;
    return false;
}

static void read_request(const char *text, const BlJTok *t, int n, int obj, BlRequest *r)
{
    size_t extra = 0;
    for (int i = obj + 1, k = 0; k < t[obj].size; k++) {
        const BlJTok *v = &t[i + 1];
        if (bl_jread_eq(text, &t[i], "module")) str_of(text, v, r->module, sizeof(r->module));
        else if (bl_jread_eq(text, &t[i], "name")) str_of(text, v, r->name, sizeof(r->name));
        else if (bl_jread_eq(text, &t[i], "version")) str_of(text, v, r->version, sizeof(r->version));
        else if (bl_jread_eq(text, &t[i], "identity")) str_of(text, v, r->identity, sizeof(r->identity));
        else if (bl_jread_eq(text, &t[i], "program_id")) str_of(text, v, r->program_id, sizeof(r->program_id));
        else if (bl_jread_eq(text, &t[i], "first")) { if (!bl_jread_int(text, v, &r->first)) r->first = 0; }
        else if (bl_jread_eq(text, &t[i], "last")) { if (!bl_jread_int(text, v, &r->last)) r->last = 0; }
        else if (extra + 2 < sizeof(r->extra)) {
            const size_t sep = extra ? 1 : 0;
            const size_t got = bl_jread_member(text, t, n, i, r->extra + extra + sep, sizeof(r->extra) - extra - sep);
            if (got) {
                if (sep) r->extra[extra] = ',';
                extra += sep + got;
            }
            r->extra[extra] = '\0';
        }
        i = bl_jread_skip(t, n, i + 1);
    }
}

BlGrantsRead bl_requests_parse(BlRequests *r, const char *text, size_t len, BlJTok *t, int cap)
{
    memset(r, 0, sizeof(*r));
    int n = 0;
    const BlGrantsRead read = open_document(text, len, t, cap, BL_REQUESTS_SCHEMA, &n);
    if (read != BlGrantsRead_Ok) return read;
    const int list = member(text, t, n, 0, "requests");
    if (list < 0 || t[list].type != BlJ_Arr) return BlGrantsRead_Bad;
    for (int i = list + 1, k = 0; k < t[list].size && r->count < BL_REQUESTS_MAX; k++) {
        BlRequest *one = &r->items[r->count];
        memset(one, 0, sizeof(*one));
        if (t[i].type == BlJ_Obj) read_request(text, t, n, i, one);
        if (bl_app_module_valid(one->module) && one->identity[0]) r->count++;
        else memset(one, 0, sizeof(*one));
        i = bl_jread_skip(t, n, i);
    }
    return BlGrantsRead_Ok;
}

size_t bl_requests_write(const BlRequests *r, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", BL_REQUESTS_SCHEMA);
    bl_json_key(&j, "requests");
    bl_json_arr(&j);
    for (size_t i = 0; i < r->count; i++) {
        const BlRequest *q = &r->items[i];
        bl_json_obj(&j);
        bl_json_kstr(&j, "module", q->module);
        bl_json_kstr(&j, "name", q->name);
        bl_json_kstr(&j, "version", q->version);
        bl_json_kstr(&j, "identity", q->identity);
        if (q->program_id[0]) bl_json_kstr(&j, "program_id", q->program_id);
        bl_json_kint(&j, "first", q->first);
        bl_json_kint(&j, "last", q->last);
        if (q->extra[0]) bl_json_members(&j, q->extra);
        bl_json_obj_end(&j);
    }
    bl_json_arr_end(&j);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

#define SEEN_AGAIN_S 3600   // an app that keeps asking does not write the card at each try

bool bl_requests_note(BlRequests *r, const BlRequest *ask, int64_t now)
{
    for (size_t i = 0; i < r->count; i++) {
        BlRequest *q = &r->items[i];
        if (strcmp(q->module, ask->module) || strcmp(q->identity, ask->identity)) continue;
        const bool other = strcmp(q->name, ask->name) || strcmp(q->version, ask->version) ||
                           strcmp(q->program_id, ask->program_id);
        if (!other && now - q->last < SEEN_AGAIN_S) return false;
        snprintf(q->name, sizeof(q->name), "%s", ask->name);
        snprintf(q->version, sizeof(q->version), "%s", ask->version);
        snprintf(q->program_id, sizeof(q->program_id), "%s", ask->program_id);
        q->last = now;
        return true;
    }
    size_t at = r->count;
    if (at == BL_REQUESTS_MAX) {
        at = 0;
        for (size_t i = 1; i < r->count; i++)
            if (r->items[i].last < r->items[at].last) at = i;
    } else {
        r->count++;
    }
    r->items[at] = *ask;
    r->items[at].first = r->items[at].last = now;
    r->items[at].extra[0] = '\0';
    return true;
}

bool bl_requests_prune(BlRequests *r, const BlGrants *g)
{
    size_t kept = 0;
    for (size_t i = 0; i < r->count; i++) {
        const BlGrant *grant = bl_grants_find(g, r->items[i].module);
        if (grant && (!grant->allowed || bl_grant_has_program(grant, r->items[i].identity))) continue;
        if (kept != i) r->items[kept] = r->items[i];
        kept++;
    }
    const bool went = kept != r->count;
    r->count = kept;
    return went;
}

// Keeps the member whose key is token `i`, as it was written.
static void keep_member(const char *text, const BlJTok *t, int n, int i, char *extra, size_t cap, size_t *len)
{
    if (*len + 2 >= cap) return;
    const size_t sep = *len ? 1 : 0;
    const size_t got = bl_jread_member(text, t, n, i, extra + *len + sep, cap - *len - sep);
    if (got) {
        if (sep) extra[*len] = ',';
        *len += sep + got;
    }
    extra[*len] = '\0';
}

static void read_activity(const char *text, const BlJTok *t, int n, int obj, BlActivity *a)
{
    size_t extra = 0;
    for (int i = obj + 1, k = 0; k < t[obj].size; k++) {
        const BlJTok *v = &t[i + 1];
        if (bl_jread_eq(text, &t[i], "module")) str_of(text, v, a->module, sizeof(a->module));
        else if (bl_jread_eq(text, &t[i], "last")) a->has_last = bl_jread_int(text, v, &a->last);
        else if (bl_jread_eq(text, &t[i], "refused")) a->has_refused = bl_jread_int(text, v, &a->refused);
        else keep_member(text, t, n, i, a->extra, sizeof(a->extra), &extra);
        i = bl_jread_skip(t, n, i + 1);
    }
}

BlGrantsRead bl_activities_parse(BlActivities *a, const char *text, size_t len, BlJTok *t, int cap)
{
    memset(a, 0, sizeof(*a));
    int n = 0;
    const BlGrantsRead read = open_document(text, len, t, cap, BL_ACTIVITY_SCHEMA, &n);
    if (read != BlGrantsRead_Ok) return read;
    const int list = member(text, t, n, 0, "apps");
    if (list < 0 || t[list].type != BlJ_Arr) return BlGrantsRead_Bad;
    size_t extra = 0;
    for (int i = 1, k = 0; k < t[0].size; k++) {
        if (bl_jread_eq(text, &t[i], "since")) { if (!bl_jread_int(text, &t[i + 1], &a->since)) a->since = 0; }
        else if (!bl_jread_eq(text, &t[i], "schema") && !bl_jread_eq(text, &t[i], "apps"))
            keep_member(text, t, n, i, a->extra, sizeof(a->extra), &extra);
        i = bl_jread_skip(t, n, i + 1);
    }
    for (int i = list + 1, k = 0; k < t[list].size && a->count < BL_ACTIVITY_MAX; k++) {
        BlActivity *one = &a->items[a->count];
        memset(one, 0, sizeof(*one));
        if (t[i].type == BlJ_Obj) read_activity(text, t, n, i, one);
        if (bl_app_module_valid(one->module) && !bl_activities_find(a, one->module)) a->count++;
        else memset(one, 0, sizeof(*one));
        i = bl_jread_skip(t, n, i);
    }
    bl_activities_saved(a);
    return BlGrantsRead_Ok;
}

size_t bl_activities_write(const BlActivities *a, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", BL_ACTIVITY_SCHEMA);
    if (a->since) bl_json_kint(&j, "since", a->since);
    bl_json_key(&j, "apps");
    bl_json_arr(&j);
    for (size_t i = 0; i < a->count; i++) {
        const BlActivity *q = &a->items[i];
        bl_json_obj(&j);
        bl_json_kstr(&j, "module", q->module);
        if (q->has_last) bl_json_kint(&j, "last", q->last);
        if (q->has_refused) bl_json_kint(&j, "refused", q->refused);
        if (q->extra[0]) bl_json_members(&j, q->extra);
        bl_json_obj_end(&j);
    }
    bl_json_arr_end(&j);
    if (a->extra[0]) bl_json_members(&j, a->extra);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

// The place of `module`, BL_ACTIVITY_MAX when it is not on record.
static size_t activity_at(const BlActivities *a, const char *module)
{
    for (size_t i = 0; i < a->count; i++)
        if (!strcmp(a->items[i].module, module)) return i;
    return BL_ACTIVITY_MAX;
}

const BlActivity *bl_activities_find(const BlActivities *a, const char *module)
{
    const size_t at = activity_at(a, module);
    return at < BL_ACTIVITY_MAX ? &a->items[at] : NULL;
}

static int64_t heard(const BlActivity *a) { return a->last > a->refused ? a->last : a->refused; }

bool bl_activities_note(BlActivities *a, const char *module, bool refused, int64_t now, int64_t gap)
{
    size_t at = activity_at(a, module);
    if (at == BL_ACTIVITY_MAX) {
        at = a->count;
        if (at == BL_ACTIVITY_MAX) {
            at = 0;
            for (size_t i = 1; i < a->count; i++)
                if (heard(&a->items[i]) < heard(&a->items[at])) at = i;
        } else {
            a->count++;
        }
        memset(&a->items[at], 0, sizeof(a->items[at]));
        snprintf(a->items[at].module, sizeof(a->items[at].module), "%s", module);
    }
    BlActivity *q = &a->items[at];
    int64_t *when = refused ? &q->refused : &q->last;
    bool *has = refused ? &q->has_refused : &q->has_last;
    const int64_t saved = refused ? q->saved_refused : q->saved_last;
    const bool saved_has = refused ? q->saved_has_refused : q->saved_has_last;
    if (now > 0) *when = now;
    *has = true;
    if (!saved_has) return true;
    // A clock set back counts as time passed, or the file would stay ahead.
    return now > 0 && (now >= saved + gap || now < saved);
}

void bl_activities_saved(BlActivities *a)
{
    for (size_t i = 0; i < a->count; i++) {
        BlActivity *q = &a->items[i];
        q->saved_last = q->last;
        q->saved_refused = q->refused;
        q->saved_has_last = q->has_last;
        q->saved_has_refused = q->has_refused;
    }
}
