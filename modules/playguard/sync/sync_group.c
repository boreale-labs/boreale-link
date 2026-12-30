// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_group.h"

#include <stdio.h>
#include <string.h>

#include "bl_json.h"
#include "sync_state.h"

static const char *const MEMBER_STATES[] = { "asked", "linked", "left" };
static const char *const PEER_STATUSES[] = { "seen", "request", "waiting", "linked", "left" };
static const char *const EVENTS[] = { "linked", "refused", "unlinked", "forgotten", "settings", "dissolved" };

const char *sync_member_state_name(SyncMemberState s)
{
    return (unsigned)s < sizeof(MEMBER_STATES) / sizeof(MEMBER_STATES[0]) ? MEMBER_STATES[s] : "";
}

const char *sync_peer_status_name(SyncPeerStatus s)
{
    return (unsigned)s < sizeof(PEER_STATUSES) / sizeof(PEER_STATUSES[0]) ? PEER_STATUSES[s] : "";
}

const char *sync_group_event_name(SyncGroupEventKind k)
{
    return (unsigned)k < sizeof(EVENTS) / sizeof(EVENTS[0]) ? EVENTS[k] : "";
}

// ---- the words ----

static bool word_chars(const char *s, size_t max)
{
    if (!s || !s[0]) return false;
    size_t n = 0;
    for (; s[n]; n++) {
        const char c = s[n];
        if (n >= max) return false;
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool sync_group_id_ok(const char *id)
{
    return word_chars(id, SYNC_GROUP_ID_MAX - 1);
}

bool sync_group_word_ok(const char *word)
{
    return word_chars(word, SYNC_GROUP_WORD_MAX - 1);
}

bool sync_group_console_ok(const char *id)
{
    if (!id) return false;
    for (int i = 0; i < SYNC_ID_LEN; i++)
        if (!((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f'))) return false;
    return id[SYNC_ID_LEN] == '\0';
}

// A string token as written (ids and words have no escapes), when it fits.
static bool tok_word(const char *text, const BlJTok *t, char *out, size_t cap)
{
    if (t->type != BlJ_Str) return false;
    const int l = t->end - t->start;
    if (l < 0 || (size_t)l >= cap) return false;
    memcpy(out, text + t->start, (size_t)l);
    out[l] = '\0';
    return true;
}

static bool state_of(const char *word, SyncMemberState *out)
{
    for (size_t i = 0; i < sizeof(MEMBER_STATES) / sizeof(MEMBER_STATES[0]); i++)
        if (!strcmp(word, MEMBER_STATES[i])) {
            *out = (SyncMemberState)i;
            return true;
        }
    return false;
}

// ---- the document ----

void sync_group_clear(SyncGroup *g)
{
    memset(g, 0, sizeof(*g));
}

// One entry of `members`. `id_ok`: it names a console; `state_ok`: in a state
// this version knows; `state_val`: the token of its state's value, -1 none.
typedef struct {
    SyncGroupMember m;
    bool            id_ok, state_ok;
    int             state_val;
} MemberTok;

static MemberTok member_tok(const char *text, const BlJTok *t, int n, int obj)
{
    MemberTok r;
    memset(&r, 0, sizeof(r));
    r.state_val = -1;
    if (t[obj].type != BlJ_Obj) return r;
    for (int i = obj + 1, k = 0; k < t[obj].size && i + 1 < n; k++) {
        const int key = i, val = i + 1;
        char word[SYNC_GROUP_WORD_MAX];
        if (bl_jread_eq(text, &t[key], "id")) {
            r.id_ok = tok_word(text, &t[val], r.m.id, sizeof(r.m.id)) && sync_group_console_ok(r.m.id);
        } else if (bl_jread_eq(text, &t[key], "state")) {
            r.state_val = val;
            r.state_ok = tok_word(text, &t[val], word, sizeof(word)) && state_of(word, &r.m.state);
        }
        i = bl_jread_skip(t, n, val);
    }
    return r;
}

static int member_index(const SyncGroup *g, const char *console)
{
    if (!console) return -1;
    for (size_t i = 0; i < g->n_members; i++)
        if (!strcmp(g->members[i].id, console)) return (int)i;
    return -1;
}

void sync_group_parse(SyncGroup *g, const char *text, size_t len)
{
    sync_group_clear(g);
    if (!text || !len) return;
    BlJTok t[SYNC_GROUP_TOKENS];
    const int n = bl_jread_parse(text, len, t, SYNC_GROUP_TOKENS);
    if (n < 1 || t[0].type != BlJ_Obj) return;
    SyncGroup r;
    sync_group_clear(&r);
    int64_t schema = 1;
    for (int i = 1, k = 0; k < t[0].size && i + 1 < n; k++) {
        const int key = i, val = i + 1;
        int64_t v;
        if (bl_jread_eq(text, &t[key], "schema")) {
            if (!bl_jread_int(text, &t[val], &schema)) return;
        } else if (bl_jread_eq(text, &t[key], "id")) {
            if (!tok_word(text, &t[val], r.id, sizeof(r.id)) || !sync_group_id_ok(r.id)) r.id[0] = '\0';
        } else if (bl_jread_eq(text, &t[key], "rev")) {
            if (bl_jread_int(text, &t[val], &v) && v >= 0 && v <= 0x7FFFFFFF) r.rev = (uint32_t)v;
        } else if (bl_jread_eq(text, &t[key], "time")) {
            sync_time_read(&r.time, text, t, n, val);   // the card's: unreadable is "not told"
        } else if (bl_jread_eq(text, &t[key], "offline_cap_min")) {
            // Not a whole number from 0: not said, the default holds.
            if (bl_jread_int(text, &t[val], &v) && v >= 0) {
                r.cap_set = true;
                r.offline_cap_min = (uint16_t)(v > SYNC_GROUP_QUOTA_MAX ? SYNC_GROUP_QUOTA_MAX : v);
            }
        } else if (bl_jread_eq(text, &t[key], "reserved_min")) {
            if (bl_jread_int(text, &t[val], &v) && v > 0) r.reserved_min = (uint16_t)(v > SYNC_GROUP_QUOTA_MAX ? SYNC_GROUP_QUOTA_MAX : v);
        } else if (bl_jread_eq(text, &t[key], "extra_min")) {
            if (bl_jread_int(text, &t[val], &v) && v > 0) r.extra_min = (uint16_t)(v > SYNC_GROUP_EXTRA_MAX ? SYNC_GROUP_EXTRA_MAX : v);
        } else if (bl_jread_eq(text, &t[key], "extra_date")) {
            if (!bl_jread_str(text, &t[val], r.extra_date, sizeof(r.extra_date)) || !sync_group_date_ok(r.extra_date))
                memset(r.extra_date, 0, sizeof(r.extra_date));
        } else if (bl_jread_eq(text, &t[key], "name")) {
            if (!bl_jread_str(text, &t[val], r.name, sizeof(r.name))) r.name[0] = '\0';
        } else if (bl_jread_eq(text, &t[key], "model")) {
            if (!bl_jread_str(text, &t[val], r.model, sizeof(r.model))) r.model[0] = '\0';
        } else if (bl_jread_eq(text, &t[key], "sync") && t[val].type == BlJ_Arr) {
            for (int e = val + 1, c = 0; c < t[val].size && e < n; c++, e = bl_jread_skip(t, n, e)) {
                char word[SYNC_GROUP_WORD_MAX];
                if (r.n_sync >= SYNC_GROUP_SYNC_MAX || !tok_word(text, &t[e], word, sizeof(word)) || !sync_group_word_ok(word)) continue;
                bool twice = false;
                for (size_t s = 0; s < r.n_sync; s++) twice = twice || !strcmp(r.sync[s], word);
                if (!twice) snprintf(r.sync[r.n_sync++], SYNC_GROUP_WORD_MAX, "%s", word);
            }
        } else if (bl_jread_eq(text, &t[key], "members") && t[val].type == BlJ_Arr) {
            for (int e = val + 1, c = 0; c < t[val].size && e < n; c++, e = bl_jread_skip(t, n, e)) {
                const MemberTok m = member_tok(text, t, n, e);
                if (!m.id_ok || !m.state_ok || r.n_members >= SYNC_GROUP_MEMBERS_MAX || member_index(&r, m.m.id) >= 0) continue;
                r.members[r.n_members++] = m.m;
            }
        }
        i = bl_jread_skip(t, n, val);
    }
    // Extra time without its day, or a day without minutes: none.
    if (!r.extra_min || !r.extra_date[0]) {
        r.extra_min = 0;
        memset(r.extra_date, 0, sizeof(r.extra_date));
    }
    if (schema < 1) return;
    if (schema > SYNC_GROUP_SCHEMA) {   // read by nobody but its own version
        g->newer = true;
        return;
    }
    *g = r;
    g->valid = true;
}

const SyncGroupMember *sync_group_member(const SyncGroup *g, const char *console)
{
    const int i = g ? member_index(g, console) : -1;
    return i < 0 ? NULL : &g->members[i];
}

uint16_t sync_group_offline_cap(const SyncGroup *g)
{
    return g && g->cap_set ? g->offline_cap_min : SYNC_GROUP_OFFLINE_CAP_DEFAULT;
}

bool sync_group_active(const SyncGroup *g)
{
    if (!g || !g->id[0]) return false;
    for (size_t i = 0; i < g->n_members; i++)
        if (g->members[i].state == SyncMember_Linked) return true;
    return false;
}

bool sync_group_empty(const SyncGroup *g)
{
    return !g || g->n_members == 0;
}

// ---- what PlayGuard does ----

static void remove_member(SyncGroup *g, size_t i)
{
    for (size_t k = i + 1; k < g->n_members; k++) g->members[k - 1] = g->members[k];
    g->n_members--;
    memset(&g->members[g->n_members], 0, sizeof(g->members[0]));
}

static bool add_member(SyncGroup *g, const char *console, SyncMemberState state)
{
    if (g->n_members >= SYNC_GROUP_MEMBERS_MAX) return false;
    SyncGroupMember *m = &g->members[g->n_members++];
    memset(m, 0, sizeof(*m));
    snprintf(m->id, sizeof(m->id), "%s", console);
    m->state = state;
    return true;
}

static void take_settings(SyncGroup *g, const SyncGroup *from)
{
    g->rev = from->rev;
    g->cap_set = from->cap_set;
    g->offline_cap_min = from->offline_cap_min;
    g->reserved_min = from->reserved_min;
    g->extra_min = from->extra_min;
    memcpy(g->extra_date, from->extra_date, sizeof(g->extra_date));
    memcpy(g->sync, from->sync, sizeof(g->sync));
    g->n_sync = from->n_sync;
}

static void no_group(SyncGroup *g)
{
    memset(g->id, 0, sizeof(g->id));
    g->rev = 0;
    g->cap_set = false;
    g->offline_cap_min = 0;
    g->reserved_min = 0;
    g->extra_min = 0;
    memset(g->extra_date, 0, sizeof(g->extra_date));
    memset(g->sync, 0, sizeof(g->sync));
    g->n_sync = 0;
}

static bool other_console(const char *self, const char *console)
{
    return sync_group_console_ok(console) && (!self || strcmp(self, console));
}

bool sync_group_ask(SyncGroup *g, const char *self, const char *console, const char *new_id)
{
    if (g->newer || !other_console(self, console)) return false;
    if (!g->id[0] && !sync_group_id_ok(new_id)) return false;
    const int i = member_index(g, console);
    if (i >= 0) {
        if (g->members[i].state != SyncMember_Left) return false;
        g->members[i].state = SyncMember_Asked;
    } else if (!add_member(g, console, SyncMember_Asked)) {
        return false;
    }
    if (!g->id[0]) snprintf(g->id, sizeof(g->id), "%s", new_id);
    g->valid = true;
    return true;
}

bool sync_group_accept(SyncGroup *g, const char *self, const char *console, const SyncGroup *card)
{
    if (g->newer || !other_console(self, console) || !card || !card->valid || !sync_group_id_ok(card->id)) return false;
    const SyncGroupMember *theirs = sync_group_member(card, self);
    if (!theirs || theirs->state == SyncMember_Left) return false;
    const bool same = !strcmp(g->id, card->id);
    if (!same && sync_group_active(g)) return false;   // linked elsewhere: that group is left first
    const int i = member_index(g, console);
    if (i >= 0 && g->members[i].state == SyncMember_Linked && same) return false;
    if (i >= 0) g->members[i].state = SyncMember_Linked;
    else if (!add_member(g, console, SyncMember_Linked)) return false;
    if (!same) {
        snprintf(g->id, sizeof(g->id), "%s", card->id);
        take_settings(g, card);
    } else if (card->rev > g->rev) {
        take_settings(g, card);
    }
    g->valid = true;
    return true;
}

bool sync_group_leave(SyncGroup *g, const char *self, const char *console)
{
    if (g->newer || !other_console(self, console)) return false;
    const int i = member_index(g, console);
    if (i >= 0) {
        if (g->members[i].state == SyncMember_Left) return false;
        g->members[i].state = SyncMember_Left;
    } else if (!add_member(g, console, SyncMember_Left)) {
        return false;
    }
    g->valid = true;
    return true;
}

bool sync_group_set_offline_cap(SyncGroup *g, uint16_t cap_min)
{
    if (g->newer || !g->id[0] || cap_min > SYNC_GROUP_QUOTA_MAX || (g->cap_set && cap_min == g->offline_cap_min)) return false;
    g->cap_set = true;
    g->offline_cap_min = cap_min;
    g->rev++;
    return true;
}

bool sync_group_set_reserved(SyncGroup *g, uint16_t reserved_min)
{
    if (g->newer || !g->id[0] || reserved_min > SYNC_GROUP_QUOTA_MAX || reserved_min == g->reserved_min) return false;
    g->reserved_min = reserved_min;
    g->rev++;
    return true;
}

bool sync_group_date_ok(const char *date)
{
    if (!date || strlen(date) != 10) return false;
    for (int i = 0; i < 10; i++) {
        const bool dash = i == 4 || i == 7;
        if (dash ? date[i] != '-' : (date[i] < '0' || date[i] > '9')) return false;
    }
    return true;
}

uint16_t sync_group_extra(const SyncGroup *g, const char *today)
{
    return g && g->extra_min && sync_group_date_ok(today) && !strcmp(g->extra_date, today) ? g->extra_min : 0;
}

bool sync_group_takes_bonus(const SyncGroup *g, uint16_t day_limit_min, bool locked, bool stopped)
{
    return g && g->valid && !g->newer && g->id[0] && sync_group_active(g) && day_limit_min < SYNC_GROUP_QUOTA_MAX && !locked && !stopped;
}

bool sync_group_add_extra(SyncGroup *g, const char *today, uint16_t minutes)
{
    if (g->newer || !g->id[0] || !minutes || !sync_group_date_ok(today)) return false;
    const uint32_t had = sync_group_extra(g, today);
    if (had >= SYNC_GROUP_EXTRA_MAX) return false;
    const uint32_t v = had + minutes;
    g->extra_min = (uint16_t)(v > SYNC_GROUP_EXTRA_MAX ? SYNC_GROUP_EXTRA_MAX : v);
    memset(g->extra_date, 0, sizeof(g->extra_date));
    memcpy(g->extra_date, today, 10);
    g->rev++;
    return true;
}

SyncReason sync_group_order(SyncGroup *g, const SyncIntent *in, const char *today, bool *changed)
{
    if (changed) *changed = false;
    // (Not sync_intent_is_group: this file only takes sync_apply.h's types, so
    // that it builds without the order parser.)
    if (in->kind != SyncIntent_GroupOfflineCap && in->kind != SyncIntent_GroupBonusTime)
        return SyncReason_UnknownEntity;
    if (g->newer) return SyncReason_Unsupported;
    if (!g->valid || !g->id[0] || !sync_group_active(g)) return SyncReason_NoGroup;
    bool did = false;
    switch (in->kind) {
    case SyncIntent_GroupOfflineCap:
        if (in->minutes > SYNC_GROUP_QUOTA_MAX) return SyncReason_OutOfRange;
        did = sync_group_set_offline_cap(g, in->minutes);
        break;
    default:   // SyncIntent_GroupBonusTime
        if (!sync_group_date_ok(today)) return SyncReason_ClockUnknown;
        if (!in->minutes) return SyncReason_Invalid;
        if (!sync_group_add_extra(g, today, in->minutes)) return SyncReason_OutOfRange;
        did = true;
        break;
    }
    if (changed) *changed = did;
    return SyncReason_None;
}

bool sync_group_set_sync(SyncGroup *g, const char (*words)[SYNC_GROUP_WORD_MAX], size_t n)
{
    if (g->newer || !g->id[0] || n > SYNC_GROUP_SYNC_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        if (!sync_group_word_ok(words[i])) return false;
        for (size_t k = 0; k < i; k++)
            if (!strcmp(words[i], words[k])) return false;
    }
    bool same = n == g->n_sync;
    for (size_t i = 0; same && i < n; i++) same = !strcmp(words[i], g->sync[i]);
    if (same) return false;
    memset(g->sync, 0, sizeof(g->sync));
    for (size_t i = 0; i < n; i++) snprintf(g->sync[i], SYNC_GROUP_WORD_MAX, "%s", words[i]);
    g->n_sync = n;
    g->rev++;
    return true;
}

// ---- group.json written again ----

typedef struct {
    char  *out;
    size_t cap, n;
    bool   over;
    bool   first;   // nothing in the object yet: no comma
} W;

static void put(W *w, const char *s, size_t l)
{
    if (w->over || w->n + l + 1 > w->cap) {
        w->over = true;
        return;
    }
    memcpy(w->out + w->n, s, l);
    w->n += l;
    w->out[w->n] = '\0';
}

static void puts_(W *w, const char *s)
{
    put(w, s, strlen(s));
}

static void comma(W *w)
{
    if (!w->first) put(w, ",", 1);
    w->first = false;
}

// A token as written, with its quotes when it is a string.
static void put_tok(W *w, const char *text, const BlJTok *t)
{
    const int q = t->type == BlJ_Str ? 1 : 0;
    put(w, text + t->start - q, (size_t)(t->end - t->start + 2 * q));
}

static void put_member(W *w, const SyncGroupMember *m)
{
    char one[64];
    snprintf(one, sizeof(one), "{\"id\":\"%s\",\"state\":\"%s\"}", m->id, sync_member_state_name(m->state));
    puts_(w, one);
}

// `members`: the entries of the file in their order, each with its state as
// `g` has it; one `g` no longer has is left out; one this version cannot read
// stays as written; the new ones follow.
static void put_members(W *w, const SyncGroup *g, const char *text, const BlJTok *t, int n, int arr)
{
    bool done[SYNC_GROUP_MEMBERS_MAX] = { false };
    bool first = true;
    puts_(w, "\"members\":[");
    for (int e = arr + 1, c = 0; arr >= 0 && t[arr].type == BlJ_Arr && c < t[arr].size && e < n; c++, e = bl_jread_skip(t, n, e)) {
        const MemberTok m = member_tok(text, t, n, e);
        const int i = m.id_ok ? member_index(g, m.m.id) : -1;
        const bool ours = m.id_ok && m.state_ok;            // one sync_group_parse read
        if (ours && (i < 0 || done[i])) continue;           // dropped since, or written twice
        if (!first) put(w, ",", 1);
        first = false;
        if (i >= 0 && !done[i] && m.state_val >= 0) {
            // As written, but for the state's value.
            const BlJTok *sv = &t[m.state_val];
            const int q = sv->type == BlJ_Str ? 1 : 0;
            put(w, text + t[e].start, (size_t)(sv->start - q - t[e].start));
            put(w, "\"", 1);
            puts_(w, sync_member_state_name(g->members[i].state));
            put(w, "\"", 1);
            put(w, text + sv->end + q, (size_t)(t[e].end - sv->end - q));
            done[i] = true;
        } else if (i >= 0 && !done[i]) {
            put_member(w, &g->members[i]);                 // it had no state at all
            done[i] = true;
        } else {
            put_tok(w, text, &t[e]);
        }
    }
    for (size_t i = 0; i < g->n_members; i++) {
        if (done[i]) continue;
        if (!first) put(w, ",", 1);
        first = false;
        put_member(w, &g->members[i]);
    }
    puts_(w, "]");
}

static void put_sync(W *w, const SyncGroup *g)
{
    puts_(w, "\"sync\":[");
    for (size_t i = 0; i < g->n_sync; i++) {
        if (i) put(w, ",", 1);
        put(w, "\"", 1);
        puts_(w, g->sync[i]);
        put(w, "\"", 1);
    }
    puts_(w, "]");
}

bool sync_group_rewrite(const char *text, size_t len, const SyncGroup *g, char *out, size_t cap, size_t *n)
{
    if (n) *n = 0;
    if (!g || g->newer || sync_group_empty(g) || !out || !cap) return false;
    BlJTok t[SYNC_GROUP_TOKENS];
    int nt = text && len ? bl_jread_parse(text, len, t, SYNC_GROUP_TOKENS) : 0;
    if (nt == -2) return false;   // more than this version reads: not ours to cut down
    const bool fresh = nt < 1 || t[0].type != BlJ_Obj;
    if (!fresh) {
        SyncGroup was;
        sync_group_parse(&was, text, len);
        if (was.newer) return false;
    }
    W w = { out, cap, 0, false, true };
    char num[48];
    bool did_schema = false, did_id = false, did_rev = false, did_cap = false, did_reserved = false, did_extra = false, did_extra_date = false, did_sync = false,
         did_members = false;
    put(&w, "{", 1);
    for (int i = 1, k = 0; !fresh && k < t[0].size && i + 1 < nt; k++) {
        const int key = i, val = i + 1;
        i = bl_jread_skip(t, nt, val);
        if (bl_jread_eq(text, &t[key], "id")) {
            if (did_id || !g->id[0]) continue;
            did_id = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"id\":\"%s\"", g->id);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "rev")) {
            if (did_rev) continue;
            did_rev = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"rev\":%u", (unsigned)g->rev);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "quota_min")) {
            // The group's own daily quota, of the builds before the day's limit
            // became what the group shares (never released). Not kept as an
            // unknown key: it would stay in the file for ever. This branch goes
            // with the release after 0.4.0.
            continue;
        } else if (bl_jread_eq(text, &t[key], "offline_cap_min")) {
            if (did_cap || !g->cap_set) continue;
            did_cap = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"offline_cap_min\":%u", (unsigned)g->offline_cap_min);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "reserved_min")) {
            if (did_reserved || !g->reserved_min) continue;
            did_reserved = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"reserved_min\":%u", (unsigned)g->reserved_min);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "extra_min")) {
            if (did_extra || !g->extra_min) continue;
            did_extra = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"extra_min\":%u", (unsigned)g->extra_min);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "extra_date")) {
            if (did_extra_date || !g->extra_min) continue;
            did_extra_date = true;
            comma(&w);
            snprintf(num, sizeof(num), "\"extra_date\":\"%s\"", g->extra_date);
            puts_(&w, num);
        } else if (bl_jread_eq(text, &t[key], "sync")) {
            if (did_sync || !g->n_sync) continue;
            did_sync = true;
            comma(&w);
            put_sync(&w, g);
        } else if (bl_jread_eq(text, &t[key], "members")) {
            if (did_members) continue;
            did_members = true;
            comma(&w);
            put_members(&w, g, text, t, nt, val);
        } else {
            if (bl_jread_eq(text, &t[key], "schema")) did_schema = true;
            comma(&w);
            put_tok(&w, text, &t[key]);
            put(&w, ":", 1);
            put_tok(&w, text, &t[val]);
        }
    }
    if (!did_schema) {
        comma(&w);
        snprintf(num, sizeof(num), "\"schema\":%d", SYNC_GROUP_SCHEMA);
        puts_(&w, num);
    }
    if (!did_id && g->id[0]) {
        comma(&w);
        snprintf(num, sizeof(num), "\"id\":\"%s\"", g->id);
        puts_(&w, num);
    }
    if (!did_rev) {
        comma(&w);
        snprintf(num, sizeof(num), "\"rev\":%u", (unsigned)g->rev);
        puts_(&w, num);
    }
    if (!did_cap && g->cap_set) {
        comma(&w);
        snprintf(num, sizeof(num), "\"offline_cap_min\":%u", (unsigned)g->offline_cap_min);
        puts_(&w, num);
    }
    if (!did_reserved && g->reserved_min) {
        comma(&w);
        snprintf(num, sizeof(num), "\"reserved_min\":%u", (unsigned)g->reserved_min);
        puts_(&w, num);
    }
    if (!did_extra && g->extra_min) {
        comma(&w);
        snprintf(num, sizeof(num), "\"extra_min\":%u", (unsigned)g->extra_min);
        puts_(&w, num);
    }
    if (!did_extra_date && g->extra_min) {
        comma(&w);
        snprintf(num, sizeof(num), "\"extra_date\":\"%s\"", g->extra_date);
        puts_(&w, num);
    }
    if (!did_sync && g->n_sync) {
        comma(&w);
        put_sync(&w, g);
    }
    if (!did_members) {
        comma(&w);
        put_members(&w, g, text, t, nt, -1);
    }
    puts_(&w, "}\n");
    if (w.over) {
        out[0] = '\0';
        return false;
    }
    if (n) *n = w.n;
    return true;
}

// ---- the card ----

static void group_keys(BlJson *j, const SyncGroup *g)
{
    const bool has = g && g->valid && g->id[0];
    bl_json_kstr_or_null(j, "id", has ? g->id : NULL);
    bl_json_kint(j, "rev", has ? (int64_t)g->rev : 0);
    // Null: the group does not say one, the default holds.
    bl_json_kint_or_null(j, "offline_cap_min", has && g->cap_set, has ? (int64_t)g->offline_cap_min : 0);
    bl_json_kint(j, "reserved_min", has ? (int64_t)g->reserved_min : 0);
    // The group's extra time and the day it is for (null: none).
    bl_json_kint(j, "extra_min", has ? (int64_t)g->extra_min : 0);
    bl_json_kstr_or_null(j, "extra_date", has && g->extra_min ? g->extra_date : NULL);
    bl_json_key(j, "sync");
    bl_json_arr(j);
    for (size_t i = 0; has && i < g->n_sync; i++) bl_json_str(j, g->sync[i]);
    bl_json_arr_end(j);
}

// The play-time settings this console tells (null: none, or no group).
static void time_key(BlJson *j, const SyncGroup *g, const SyncTime *time)
{
    bl_json_key(j, "time");
    if (g && g->valid && sync_group_active(g) && time && time->set) sync_time_put(j, time);
    else bl_json_null(j);
}

size_t sync_group_card_build(const SyncGroup *g, const char *name, const char *model, const SyncTime *time, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_GROUP_SCHEMA);
    bl_json_kstr_or_null(&j, "name", name);
    bl_json_kstr_or_null(&j, "model", model);
    group_keys(&j, g);
    time_key(&j, g, time);
    bl_json_key(&j, "members");
    bl_json_arr(&j);
    // The entries stand without a group id too: a request refused by a console that has none.
    for (size_t i = 0; g && g->valid && i < g->n_members; i++) {
        bl_json_obj(&j);
        bl_json_kstr(&j, "id", g->members[i].id);
        bl_json_kstr(&j, "state", sync_member_state_name(g->members[i].state));
        bl_json_obj_end(&j);
    }
    bl_json_arr_end(&j);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

// ---- the other consoles ----

static void peer_init(SyncGroupPeer *q, const char *console)
{
    memset(q, 0, sizeof(*q));
    snprintf(q->id, sizeof(q->id), "%s", console);
    q->online = -1;
    q->used_min = q->spent_min = q->limit_today_min = q->remaining_min = q->activity_min = -1;
}

void sync_group_peers_clear(SyncGroupPeers *p)
{
    memset(p, 0, sizeof(*p));
}

static SyncGroupPeer *find_peer(SyncGroupPeers *p, const char *console)
{
    if (!console || !console[0]) return NULL;
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++)
        if (!strcmp(p->peers[i].id, console)) return &p->peers[i];
    return NULL;
}

const SyncGroupPeer *sync_group_peer(const SyncGroupPeers *p, const char *console)
{
    return find_peer((SyncGroupPeers *)p, console);
}

size_t sync_group_peers_count(const SyncGroupPeers *p)
{
    size_t n = 0;
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++) n += p->peers[i].id[0] ? 1 : 0;
    return n;
}

// How much a console matters to this one: a member (2), one whose card names
// this console (1), a stranger (0).
static int weight(const SyncGroup *mine, const char *self, const char *console, const SyncGroup *card)
{
    if (mine && sync_group_member(mine, console)) return 2;
    if (card && card->valid && self && sync_group_member(card, self)) return 1;
    return 0;
}

// Its slot, a free one, or the one of a console that matters less.
static SyncGroupPeer *slot(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console, const SyncGroup *card)
{
    SyncGroupPeer *q = find_peer(p, console);
    if (q) return q;
    const int w = weight(mine, self, console, card);
    SyncGroupPeer *least = NULL;
    int least_w = w;
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++) {
        q = &p->peers[i];
        if (!q->id[0]) {
            peer_init(q, console);
            return q;
        }
        const int qw = weight(mine, self, q->id, q->card ? &q->group : NULL);
        if (qw < least_w) {
            least = q;
            least_w = qw;
        }
    }
    if (least) peer_init(least, console);
    return least;
}

bool sync_group_peers_card(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console,
                           const char *text, size_t len)
{
    if (!other_console(self, console)) return false;
    SyncGroup card;
    sync_group_parse(&card, text, len);
    if (!card.valid) {
        // Cleared, unreadable or newer: nothing is known of it any more. A
        // stranger leaves the table, a member keeps its slot.
        SyncGroupPeer *q = find_peer(p, console);
        if (!q) return false;
        if (!(mine && sync_group_member(mine, console))) {
            memset(q, 0, sizeof(*q));
            return true;
        }
        if (!q->card) return false;
        q->card = false;
        sync_group_clear(&q->group);
        return true;
    }
    SyncGroupPeer *q = slot(p, mine, self, console, &card);
    if (!q) return false;
    // It asks for a link: what it answered before is over.
    const SyncGroupMember *asks = sync_group_member(&card, self);
    if (asks && asks->state != SyncMember_Left) q->refused = false;
    if (q->card && !memcmp(&q->group, &card, sizeof(card))) return false;
    q->card = true;
    q->group = card;
    return true;
}

bool sync_group_peers_availability(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console,
                                   const char *text, size_t len, uint64_t now_ms)
{
    if (!sync_group_console_ok(console) || !mine || !sync_group_member(mine, console)) return false;
    SyncGroupPeer *q = slot(p, mine, self, console, NULL);
    if (!q) return false;
    const int8_t online = len == 6 && !memcmp(text, "online", 6) ? 1 : len == 7 && !memcmp(text, "offline", 7) ? 0 : -1;
    if (q->online == online) return false;
    q->online = online;
    q->online_at_ms = now_ms;
    return true;
}

bool sync_group_peers_link_lost(SyncGroupPeers *p, uint64_t now_ms)
{
    bool changed = false;
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++) {
        if (!p->peers[i].id[0] || p->peers[i].online < 0) continue;
        p->peers[i].online = -1;
        p->peers[i].online_at_ms = now_ms;
        changed = true;
    }
    return changed;
}

bool sync_group_peers_prune(SyncGroupPeers *p, const SyncGroup *mine)
{
    bool erased = false;
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++) {
        SyncGroupPeer *q = &p->peers[i];
        if (!q->id[0]) continue;
        const SyncGroupMember *m = mine ? sync_group_member(mine, q->id) : NULL;
        if (m) q->refused = false;   // asked again, or taken up otherwise: the old answer is over
        if (m && m->state == SyncMember_Linked) continue;
        if (q->online < 0 && !q->state_ok && !q->state_at_ms && !q->online_at_ms) continue;
        const SyncGroupPeer was = *q;
        peer_init(q, was.id);
        q->card = was.card;
        q->group = was.group;
        q->refused = was.refused;
        erased = true;
    }
    return erased;
}

static int32_t minutes_of(const char *text, const BlJTok *t)
{
    int64_t v;
    return bl_jread_int(text, t, &v) && v >= 0 && v <= 100000 ? (int32_t)v : -1;
}

// The value of `name` in the object `obj`, -1 none.
static int member_of(const char *text, const BlJTok *t, int n, int obj, const char *name)
{
    if (t[obj].type != BlJ_Obj) return -1;
    for (int i = obj + 1, k = 0; k < t[obj].size && i + 1 < n; k++) {
        if (bl_jread_eq(text, &t[i], name)) return i + 1;
        i = bl_jread_skip(t, n, i + 1);
    }
    return -1;
}

bool sync_group_peers_state(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console, const char *text,
                            size_t len, BlJTok *toks, int n_toks, uint64_t now_ms)
{
    if (!sync_group_console_ok(console) || !mine || !sync_group_member(mine, console)) return false;
    SyncGroupPeer *q = slot(p, mine, self, console, NULL);
    if (!q) return false;
    SyncGroupPeer r = *q;
    r.state_ok = false;
    r.state_ts = 0;
    r.local_date[0] = '\0';
    r.used_min = r.spent_min = r.limit_today_min = r.remaining_min = r.activity_min = -1;
    r.state_at_ms = 0;
    const int n = text && len ? bl_jread_parse(text, len, toks, n_toks) : 0;
    if (n >= 1 && toks[0].type == BlJ_Obj) {
        int64_t schema = 1, v;
        int at;
        if ((at = member_of(text, toks, n, 0, "schema")) >= 0 && !bl_jread_int(text, &toks[at], &schema)) schema = 0;
        if (schema >= 1 && schema <= SYNC_SCHEMA) {
            r.state_ok = true;
            r.state_at_ms = now_ms;
            if ((at = member_of(text, toks, n, 0, "ts")) >= 0 && bl_jread_int(text, &toks[at], &v) && v > 0) r.state_ts = v;
            if ((at = member_of(text, toks, n, 0, "local_date")) >= 0 && !tok_word(text, &toks[at], r.local_date, sizeof(r.local_date)))
                r.local_date[0] = '\0';
            const int timer = member_of(text, toks, n, 0, "timer");
            if (timer >= 0) {
                if ((at = member_of(text, toks, n, timer, "used_min")) >= 0) r.used_min = minutes_of(text, &toks[at]);
                if ((at = member_of(text, toks, n, timer, "spent_raw_min")) >= 0) r.spent_min = minutes_of(text, &toks[at]);
                if ((at = member_of(text, toks, n, timer, "limit_today_min")) >= 0) r.limit_today_min = minutes_of(text, &toks[at]);
                if ((at = member_of(text, toks, n, timer, "remaining_min")) >= 0) r.remaining_min = minutes_of(text, &toks[at]);
            }
            const int activity = member_of(text, toks, n, 0, "activity_today");
            if (activity >= 0 && (at = member_of(text, toks, n, activity, "used_min")) >= 0) r.activity_min = minutes_of(text, &toks[at]);
        }
    }
    // The same day told again is no news: when it came does not count.
    const bool same = r.state_ok == q->state_ok && r.state_ts == q->state_ts && !strcmp(r.local_date, q->local_date) &&
                      r.used_min == q->used_min && r.spent_min == q->spent_min && r.limit_today_min == q->limit_today_min &&
                      r.remaining_min == q->remaining_min && r.activity_min == q->activity_min;
    *q = r;
    return !same;
}

// What its card says of this console; NULL when it is not known or does not name it.
static const SyncGroupMember *theirs_of(const SyncGroupPeer *q, const char *self)
{
    return q && q->card ? sync_group_member(&q->group, self) : NULL;
}

SyncPeerStatus sync_group_status(const SyncGroup *mine, const char *self, const SyncGroupPeers *p, const char *console)
{
    const SyncGroupMember *m = mine ? sync_group_member(mine, console) : NULL;
    if (m) return m->state == SyncMember_Asked ? SyncPeer_Waiting : m->state == SyncMember_Linked ? SyncPeer_Linked : SyncPeer_Left;
    const SyncGroupMember *theirs = theirs_of(sync_group_peer(p, console), self);
    return theirs && theirs->state == SyncMember_Asked ? SyncPeer_Request : SyncPeer_Seen;
}

static void event(SyncGroupEvent *ev, size_t *n, SyncGroupEventKind kind, const char *console)
{
    if (*n >= SYNC_GROUP_EVENTS_MAX) return;
    ev[*n].kind = kind;
    snprintf(ev[*n].console, sizeof(ev[*n].console), "%s", console ? console : "");
    (*n)++;
}

size_t sync_group_settle(SyncGroup *mine, const char *self, const SyncGroupPeers *p, SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX])
{
    size_t n = 0;
    if (!mine || !mine->valid || mine->newer) return 0;
    for (size_t i = mine->n_members; i-- > 0;) {
        SyncGroupMember *m = &mine->members[i];
        const SyncGroupPeer *q = sync_group_peer(p, m->id);
        if (!q || !q->card) continue;   // nothing read of it: nothing changes
        const SyncGroupMember *theirs = theirs_of(q, self);
        const bool lists = theirs && theirs->state != SyncMember_Left;
        const bool same = mine->id[0] && !strcmp(mine->id, q->group.id);
        char id[SYNC_ID_LEN + 1];
        snprintf(id, sizeof(id), "%s", m->id);
        switch (m->state) {
        case SyncMember_Asked:
            if (theirs && theirs->state == SyncMember_Left) {
                remove_member(mine, i);
                event(ev, &n, SyncGroupEvent_Refused, id);
            } else if (lists && same) {
                m->state = SyncMember_Linked;
                event(ev, &n, SyncGroupEvent_Linked, id);
            }
            break;
        case SyncMember_Linked:
            if (!lists || !same) {
                remove_member(mine, i);
                event(ev, &n, SyncGroupEvent_Unlinked, id);
            }
            break;
        case SyncMember_Left:
            if (!lists) {
                remove_member(mine, i);
                event(ev, &n, SyncGroupEvent_Forgotten, id);
            }
            break;
        }
    }
    // The group's settings: the highest revision among the linked members.
    const SyncGroupPeer *newest = NULL;
    for (size_t i = 0; i < mine->n_members; i++) {
        if (mine->members[i].state != SyncMember_Linked) continue;
        const SyncGroupPeer *q = sync_group_peer(p, mine->members[i].id);
        if (!q || !q->card || strcmp(q->group.id, mine->id)) continue;
        if (q->group.rev > mine->rev && (!newest || q->group.rev > newest->group.rev)) newest = q;
    }
    if (newest) {
        take_settings(mine, &newest->group);
        event(ev, &n, SyncGroupEvent_Settings, newest->id);
    }
    if (mine->n_members == 0 && mine->id[0]) {   // a group there was: over
        no_group(mine);
        event(ev, &n, SyncGroupEvent_Dissolved, NULL);
    }
    return n;
}

size_t sync_group_followed(const SyncGroup *g, char ids[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1])
{
    size_t n = 0;
    for (size_t i = 0; g && g->valid && g->id[0] && i < g->n_members; i++)
        if (g->members[i].state == SyncMember_Linked) snprintf(ids[n++], SYNC_ID_LEN + 1, "%s", g->members[i].id);
    return n;
}

void sync_group_peers_refused(SyncGroupPeers *p, const char *console)
{
    SyncGroupPeer *q = find_peer(p, console);
    if (q) q->refused = true;
}

// ---- the view ----

static void view_console(BlJson *j, const SyncGroup *mine, const char *self, const SyncGroupPeers *p, const char *console)
{
    const SyncGroupPeer *q = sync_group_peer(p, console);
    const bool card = q && q->card;
    bl_json_obj(j);
    bl_json_kstr(j, "id", console);
    bl_json_kstr_or_null(j, "name", card ? q->group.name : NULL);
    bl_json_kstr_or_null(j, "model", card ? q->group.model : NULL);
    bl_json_kstr(j, "status", sync_peer_status_name(sync_group_status(mine, self, p, console)));
    const SyncPeerStatus status = sync_group_status(mine, self, p, console);
    // Only a linked console is followed: of another one, what was last heard may be old.
    bl_json_kbool_or_null(j, "online", status == SyncPeer_Linked && q && q->online >= 0, q && q->online == 1);
    // Its own group, as its card says it: what a request would have this console join.
    bl_json_kstr_or_null(j, "group", card ? q->group.id : NULL);
    // The revision of the play-time settings it tells (null: none told).
    bl_json_kint_or_null(j, "time_rev", card && q->group.time.set, card ? (int64_t)q->group.time.rev : 0);
    if (status == SyncPeer_Seen && q && q->refused) bl_json_kbool(j, "refused", true);
    bl_json_obj_end(j);
}

size_t sync_group_view_build(const SyncGroup *mine, const char *self, const SyncGroupPeers *p, const SyncTime *time, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_GROUP_VIEW_SCHEMA);
    bl_json_kstr_or_null(&j, "console", self);
    group_keys(&j, mine);
    time_key(&j, mine, time);
    bl_json_kbool(&j, "active", mine && mine->valid && sync_group_active(mine));
    bl_json_key(&j, "consoles");
    bl_json_arr(&j);
    for (size_t i = 0; i < SYNC_GROUP_PEERS_MAX; i++)
        if (p->peers[i].id[0]) view_console(&j, mine, self, p, p->peers[i].id);
    // The members no card was ever read of.
    for (size_t i = 0; mine && mine->valid && i < mine->n_members; i++)
        if (!sync_group_peer(p, mine->members[i].id)) view_console(&j, mine, self, p, mine->members[i].id);
    bl_json_arr_end(&j);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}
