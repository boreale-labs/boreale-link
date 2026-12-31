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
