// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_owners.h"

#include <string.h>

// 16 hex digits at `p`; lower case too when `any_case`.
static bool hex16(const char *p, bool any_case, uint64_t *out)
{
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        const char c = p[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A') + 10;
        else if (any_case && c >= 'a' && c <= 'f') d = (unsigned)(c - 'a') + 10;
        else return false;
        v = (v << 4) | d;
    }
    *out = v;
    return true;
}

// The entry at token `val`'s "account" (32 hex digits, upper case as PlayGuard takes them).
static bool account_of(const char *text, const BlJTok *t, int n, int val, uint64_t uid[2])
{
    if (t[val].type != BlJ_Obj) return false;
    for (int i = val + 1, k = 0; k < t[val].size && i < n; k++) {
        const BlJTok *v = &t[i + 1];
        if (bl_jread_eq(text, &t[i], "account"))
            return v->type == BlJ_Str && v->end - v->start == 32 && hex16(text + v->start, false, &uid[0]) &&
                   hex16(text + v->start + 16, false, &uid[1]) && (uid[0] || uid[1]);
        i = bl_jread_skip(t, n, i + 1);
    }
    return false;
}

static bool add(PlayLogOwners *o, uint64_t title, const uint64_t uid[2])
{
    if (o->n == PLAYLOG_OWNED_MAX) return false;
    uint8_t a = 0;
    while (a < o->n_accounts && (o->accounts[a][0] != uid[0] || o->accounts[a][1] != uid[1])) a++;
    if (a == o->n_accounts) {
        if (a == PLAYLOG_OWNERS_MAX) return false;
        o->accounts[a][0] = uid[0];
        o->accounts[a][1] = uid[1];
        o->n_accounts++;
    }
    o->ids[o->n] = title;
    o->who[o->n] = a;
    o->n++;
    return true;
}

SyncOwnersStatus sync_owners_parse(PlayLogOwners *o, const char *text, size_t len, BlJTok *toks, int n_toks)
{
    memset(o, 0, sizeof(*o));
    const BlJTok *t = toks;
    const int n = bl_jread_parse(text, len, toks, n_toks);
    if (n == -2) return SyncOwners_TooLong;
    if (n < 1 || t[0].type != BlJ_Obj) return SyncOwners_Unreadable;
    int64_t schema = 1;
    int titles = 0;   // its token, 0 none
    for (int i = 1, k = 0; k < t[0].size && i < n; k++) {
        const int val = i + 1;
        if (bl_jread_eq(text, &t[i], "schema")) {
            if (!bl_jread_int(text, &t[val], &schema) || schema < 1) return SyncOwners_Unreadable;
        } else if (bl_jread_eq(text, &t[i], "titles") && t[val].type == BlJ_Obj) {
            titles = val;
        }
        i = bl_jread_skip(t, n, val);
    }
    if (schema > SYNC_OWNERS_SCHEMA) return SyncOwners_Newer;
    for (int i = titles + 1, k = 0; titles && k < t[titles].size && i < n; k++) {
        uint64_t title = 0, uid[2];
        const bool ok = t[i].end - t[i].start == 16 && hex16(text + t[i].start, true, &title) && title &&
                        account_of(text, t, n, i + 1, uid) && add(o, title, uid);
        if (!ok) o->skipped++;
        i = bl_jread_skip(t, n, i + 1);
    }
    return SyncOwners_Read;
}
