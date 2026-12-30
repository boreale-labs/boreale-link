// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_people.h"

#include <stdio.h>
#include <string.h>

#include "bl_json.h"

// An unknown member as written, kept when the file is rewritten.
#define KEPT_MAX 512

void sync_people_clear(SyncPeople *p)
{
    memset(p, 0, sizeof(*p));
}

bool sync_people_uid_ok(const char *uid)
{
    if (!uid) return false;
    for (int i = 0; i < SYNC_PEOPLE_UID_LEN; i++)
        if (!((uid[i] >= '0' && uid[i] <= '9') || (uid[i] >= 'a' && uid[i] <= 'f'))) return false;
    return uid[SYNC_PEOPLE_UID_LEN] == '\0';
}

// The value of the member `name` of the object `obj`; -1: none.
static int member_of(const char *text, const BlJTok *t, int n, int obj, const char *name)
{
    if (obj < 0 || t[obj].type != BlJ_Obj) return -1;
    for (int i = obj + 1, k = 0; k < t[obj].size && i + 1 < n; k++) {
        const int key = i, val = i + 1;
        if (bl_jread_eq(text, &t[key], name)) return val;
        i = bl_jread_skip(t, n, val);
    }
    return -1;
}

static bool str_of(const char *text, const BlJTok *t, int n, int obj, const char *name, char *out, size_t cap)
{
    const int v = member_of(text, t, n, obj, name);
    out[0] = '\0';
    if (v < 0 || t[v].type != BlJ_Str) return false;
    // An id is taken whole or not at all: bl_jread_str would cut it.
    if (cap < SYNC_PEOPLE_NAME_MAX && (size_t)(t[v].end - t[v].start) >= cap) return false;
    return bl_jread_str(text, &t[v], out, cap);
}

int sync_people_of(const SyncPeople *p, const char *console, const char *uid)
{
    if (!console || !uid) return -1;
    for (size_t i = 0; i < p->n_accounts; i++)
        if (!strcmp(p->accounts[i].console, console) && !strcmp(p->accounts[i].uid, uid)) return p->accounts[i].person;
    return -1;
}

int sync_people_person(const SyncPeople *p, const char *id)
{
    if (!id) return -1;
    for (size_t i = 0; i < p->n_people; i++)
        if (!strcmp(p->people[i].id, id)) return (int)i;
    return -1;
}

void sync_people_parse(SyncPeople *p, const char *text, size_t len, BlJTok *t, int n_toks)
{
    sync_people_clear(p);
    if (!text || !len) return;
    const int n = bl_jread_parse(text, len, t, n_toks);
    if (n < 1 || t[0].type != BlJ_Obj) return;
    int64_t schema = 0, rev = 0;
    const int sv = member_of(text, t, n, 0, "schema");
    if (sv < 0 || !bl_jread_int(text, &t[sv], &schema) || schema < 1) return;
    if (schema > SYNC_PEOPLE_SCHEMA) {
        p->newer = true;
        return;
    }
    const int rv = member_of(text, t, n, 0, "rev");
    if (rv >= 0 && bl_jread_int(text, &t[rv], &rev) && rev > 0 && rev <= UINT32_MAX) p->rev = (uint32_t)rev;
    if (!str_of(text, t, n, 0, "group", p->group, sizeof(p->group)) || !sync_group_id_ok(p->group)) p->group[0] = '\0';
    if (!str_of(text, t, n, 0, "by", p->by, sizeof(p->by)) || !sync_group_console_ok(p->by)) p->by[0] = '\0';
    p->valid = true;
    const int arr = member_of(text, t, n, 0, "people");
    if (arr < 0 || t[arr].type != BlJ_Arr) return;
    for (int i = arr + 1, k = 0; k < t[arr].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
        if (p->n_people >= SYNC_PEOPLE_MAX) break;
        SyncPerson *q = &p->people[p->n_people];
        if (!str_of(text, t, n, i, "id", q->id, sizeof(q->id)) || !sync_group_id_ok(q->id) || sync_people_person(p, q->id) >= 0) continue;
        str_of(text, t, n, i, "name", q->name, sizeof(q->name));
        const int list = member_of(text, t, n, i, "accounts");
        if (list < 0 || t[list].type != BlJ_Arr) continue;
        size_t taken = 0;
        for (int j = list + 1, m = 0; m < t[list].size && j < n; m++, j = bl_jread_skip(t, n, j)) {
            if (p->n_accounts >= SYNC_PEOPLE_ACCOUNTS_MAX) break;
            SyncPersonAccount *a = &p->accounts[p->n_accounts];
            if (!str_of(text, t, n, j, "console", a->console, sizeof(a->console)) || !sync_group_console_ok(a->console)) continue;
            if (!str_of(text, t, n, j, "uid", a->uid, sizeof(a->uid)) || !sync_people_uid_ok(a->uid)) continue;
            if (sync_people_of(p, a->console, a->uid) >= 0) continue;
            a->person = (uint8_t)p->n_people;
            p->n_accounts++;
            taken++;
        }
        if (taken) p->n_people++;
    }
}

// ---- the changes ----

static void remove_account(SyncPeople *p, size_t at)
{
    const uint8_t person = p->accounts[at].person;
    memmove(&p->accounts[at], &p->accounts[at + 1], (p->n_accounts - at - 1) * sizeof(p->accounts[0]));
    p->n_accounts--;
    for (size_t i = 0; i < p->n_accounts; i++)
        if (p->accounts[i].person == person) return;
    // The last account of that person: the person goes, the indexes follow.
    memmove(&p->people[person], &p->people[person + 1], (p->n_people - person - 1u) * sizeof(p->people[0]));
    p->n_people--;
    for (size_t i = 0; i < p->n_accounts; i++)
        if (p->accounts[i].person > person) p->accounts[i].person--;
}

static int account_index(const SyncPeople *p, const char *console, const char *uid)
{
    if (!console || !uid) return -1;
    for (size_t i = 0; i < p->n_accounts; i++)
        if (!strcmp(p->accounts[i].console, console) && !strcmp(p->accounts[i].uid, uid)) return (int)i;
    return -1;
}

bool sync_people_put(SyncPeople *p, const char *id, const char *name, const char *console, const char *uid)
{
    if (!sync_group_id_ok(id) || !sync_group_console_ok(console) || !sync_people_uid_ok(uid)) return false;
    const int at = account_index(p, console, uid);
    if (at >= 0) {
        if (!strcmp(p->people[p->accounts[at].person].id, id)) return false;
        // Room for the new person is made by taking the account out first.
        if (sync_people_person(p, id) < 0 && p->n_people >= SYNC_PEOPLE_MAX) {
            size_t others = 0;
            for (size_t i = 0; i < p->n_accounts; i++) others += p->accounts[i].person == p->accounts[at].person;
            if (others > 1) return false;
        }
        remove_account(p, (size_t)at);
    } else if (p->n_accounts >= SYNC_PEOPLE_ACCOUNTS_MAX || (sync_people_person(p, id) < 0 && p->n_people >= SYNC_PEOPLE_MAX)) {
        return false;
    }
    int person = sync_people_person(p, id);
    if (person < 0) {
        person = (int)p->n_people++;
        snprintf(p->people[person].id, sizeof(p->people[person].id), "%s", id);
        snprintf(p->people[person].name, sizeof(p->people[person].name), "%s", name ? name : "");
    }
    SyncPersonAccount *a = &p->accounts[p->n_accounts++];
    memcpy(a->console, console, sizeof(a->console));
    memcpy(a->uid, uid, sizeof(a->uid));
    a->person = (uint8_t)person;
    return true;
}

bool sync_people_remove(SyncPeople *p, const char *console, const char *uid)
{
    const int at = account_index(p, console, uid);
    if (at < 0) return false;
    remove_account(p, (size_t)at);
    return true;
}

bool sync_people_forget(SyncPeople *p, const char *console)
{
    bool changed = false;
    for (size_t i = p->n_accounts; console && i-- > 0;)
        if (!strcmp(p->accounts[i].console, console)) {
            remove_account(p, i);
            changed = true;
        }
    return changed;
}

void sync_people_stamp(SyncPeople *p, const char *group, const char *self)
{
    p->rev++;
    snprintf(p->group, sizeof(p->group), "%s", group ? group : "");
    snprintf(p->by, sizeof(p->by), "%s", self ? self : "");
    p->valid = true;
}

bool sync_people_takes(const SyncPeople *mine, const SyncPeople *theirs, const char *group)
{
    if (!group || !group[0] || !theirs->valid || strcmp(theirs->group, group) || mine->newer) return false;
    if (!mine->valid || strcmp(mine->group, group)) return true;
    if (theirs->rev != mine->rev) return theirs->rev > mine->rev;
    return strcmp(theirs->by, mine->by) < 0;
}

// ---- the document ----

// The members of the object `obj` this version does not know.
static void keep_unknown(BlJson *j, const char *text, const BlJTok *t, int n, int obj, const char *const *known)
{
    if (obj < 0 || t[obj].type != BlJ_Obj) return;
    char one[KEPT_MAX];
    for (int i = obj + 1, k = 0; k < t[obj].size && i + 1 < n; k++) {
        const int key = i, val = i + 1;
        i = bl_jread_skip(t, n, val);
        bool mine = false;
        for (size_t m = 0; known[m] && !mine; m++) mine = bl_jread_eq(text, &t[key], known[m]);
        if (!mine && bl_jread_member(text, t, n, key, one, sizeof(one))) bl_json_members(j, one);
    }
}

// The person of the file with `id`, and the account of the file (whoever it
// was in); -1: none.
static int old_person(const char *text, const BlJTok *t, int n, int arr, const char *id)
{
    if (arr < 0 || t[arr].type != BlJ_Arr) return -1;
    char word[SYNC_GROUP_ID_MAX];
    for (int i = arr + 1, k = 0; k < t[arr].size && i < n; k++, i = bl_jread_skip(t, n, i))
        if (str_of(text, t, n, i, "id", word, sizeof(word)) && !strcmp(word, id)) return i;
    return -1;
}

static int old_account(const char *text, const BlJTok *t, int n, int arr, const SyncPersonAccount *a)
{
    if (arr < 0 || t[arr].type != BlJ_Arr) return -1;
    char console[SYNC_ID_LEN + 1], uid[SYNC_PEOPLE_UID_LEN + 1];
    for (int i = arr + 1, k = 0; k < t[arr].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
        const int list = member_of(text, t, n, i, "accounts");
        if (list < 0 || t[list].type != BlJ_Arr) continue;
        for (int j = list + 1, m = 0; m < t[list].size && j < n; m++, j = bl_jread_skip(t, n, j))
            if (str_of(text, t, n, j, "console", console, sizeof(console)) && str_of(text, t, n, j, "uid", uid, sizeof(uid)) &&
                !strcmp(console, a->console) && !strcmp(uid, a->uid))
                return j;
    }
    return -1;
}

bool sync_people_rewrite(const char *text, size_t len, const SyncPeople *p, BlJTok *t, int n_toks, char *out, size_t cap, size_t *n_out)
{
    static const char *const TOP[] = { "schema", "group", "rev", "by", "people", NULL };
    static const char *const PERSON[] = { "id", "name", "accounts", NULL };
    static const char *const ACCOUNT[] = { "console", "uid", NULL };
    if (n_out) *n_out = 0;
    if (!p || p->newer || !out || !cap) return false;
    out[0] = '\0';
    int n = text && len ? bl_jread_parse(text, len, t, n_toks) : 0;
    if (n == -2) return false;   // more than this version reads: not ours to cut down
    if (n < 1 || t[0].type != BlJ_Obj) n = 0;
    int arr = -1;
    if (n) {
        const int sv = member_of(text, t, n, 0, "schema");
        int64_t schema = 0;
        if (sv >= 0 && bl_jread_int(text, &t[sv], &schema) && schema > SYNC_PEOPLE_SCHEMA) return false;
        arr = member_of(text, t, n, 0, "people");
    }
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_PEOPLE_SCHEMA);
    bl_json_kstr(&j, "group", p->group);
    bl_json_kint(&j, "rev", p->rev);
    bl_json_kstr(&j, "by", p->by);
    bl_json_key(&j, "people");
    bl_json_arr(&j);
    for (size_t i = 0; i < p->n_people; i++) {
        bl_json_obj(&j);
        bl_json_kstr(&j, "id", p->people[i].id);
        bl_json_kstr(&j, "name", p->people[i].name);
        bl_json_key(&j, "accounts");
        bl_json_arr(&j);
        for (size_t k = 0; k < p->n_accounts; k++) {
            if (p->accounts[k].person != i) continue;
            bl_json_obj(&j);
            bl_json_kstr(&j, "console", p->accounts[k].console);
            bl_json_kstr(&j, "uid", p->accounts[k].uid);
            if (n) keep_unknown(&j, text, t, n, old_account(text, t, n, arr, &p->accounts[k]), ACCOUNT);
            bl_json_obj_end(&j);
        }
        bl_json_arr_end(&j);
        if (n) keep_unknown(&j, text, t, n, old_person(text, t, n, arr, p->people[i].id), PERSON);
        bl_json_obj_end(&j);
    }
    bl_json_arr_end(&j);
    if (n) keep_unknown(&j, text, t, n, 0, TOP);
    bl_json_obj_end(&j);
    const size_t w = bl_json_end(&j);
    if (!w) {
        out[0] = '\0';
        return false;
    }
    if (n_out) *n_out = w;
    return true;
}
