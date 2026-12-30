// sync_group_activity — see the header.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_group_activity.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bl_json.h"
#include "bl_trace.h"
#include "sync_week.h"

#define TAG          "gact"
#define MAX_SECONDS  86400
#define ROW_TOKENS   48
#define HEAD_LINES   64
#define PATH_BUF     (SYNC_GA_PATH + 40)   // a folder and a file's name in it

// ---- small things ----

static void copy(char *out, size_t cap, const char *s)
{
    size_t n = s ? strlen(s) : 0;
    if (n >= cap) n = cap - 1;
    if (n) memmove(out, s, n);
    out[n] = '\0';
}

static bool date_ok(const char *d)
{
    return d && strlen(d) == 10 && sync_week_date_valid(d);
}

static int year_of(const char *date)
{
    return (date[0] - '0') * 1000 + (date[1] - '0') * 100 + (date[2] - '0') * 10 + (date[3] - '0');
}

// `n` hex digits, put in lower case. false: anything else.
static bool hex_lower(char *s, size_t n)
{
    if (strlen(s) != n) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        s[i] = c;
    }
    return true;
}

static uint32_t fnv(const char *s, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h ? h : 1;
}

// ---- reading JSON ----

// The value of `key` in the object `obj`, -1 when it has none.
static int member(const char *text, const BlJTok *t, int n, int obj, const char *key)
{
    if (obj < 0 || obj >= n || t[obj].type != BlJ_Obj) return -1;
    int i = obj + 1;
    for (int k = 0; k < t[obj].size && i + 1 < n; k++) {
        if (bl_jread_eq(text, &t[i], key)) return i + 1;
        i = bl_jread_skip(t, n, i + 1);
    }
    return -1;
}

static bool str_at(const char *text, const BlJTok *t, int n, int obj, const char *key, char *out, size_t cap)
{
    const int v = member(text, t, n, obj, key);
    out[0] = '\0';
    return v >= 0 && t[v].type == BlJ_Str && bl_jread_str(text, &t[v], out, cap);
}

static bool int_at(const char *text, const BlJTok *t, int n, int obj, const char *key, int64_t *out)
{
    const int v = member(text, t, n, obj, key);
    return v >= 0 && t[v].type == BlJ_Prim && bl_jread_int(text, &t[v], out);
}

static bool bool_at(const char *text, const BlJTok *t, int n, int obj, const char *key)
{
    const int v = member(text, t, n, obj, key);
    bool b = false;
    return v >= 0 && t[v].type == BlJ_Prim && bl_jread_bool(text, &t[v], &b) && b;
}

// A date, "" for null or none. false: there, and not a date.
static bool date_at(const char *text, const BlJTok *t, int n, int obj, const char *key, char out[11])
{
    const int v = member(text, t, n, obj, key);
    out[0] = '\0';
    if (v < 0 || t[v].type == BlJ_Prim) return true;   // absent or null
    char d[16];
    if (t[v].type != BlJ_Str || !bl_jread_str(text, &t[v], d, sizeof(d)) || !date_ok(d)) return false;
    copy(out, 11, d);
    return true;
}

// The document's schema: absent counts as 1. false: newer than this version reads.
static bool schema_known(const char *text, const BlJTok *t, int n)
{
    int64_t schema = 1;
    int_at(text, t, n, 0, "schema", &schema);
    return schema >= 1 && schema <= SYNC_GA_SCHEMA;
}

// ---- a row ----

static bool row_from(const char *text, const BlJTok *t, int n, int obj, SyncGaRow *r)
{
    memset(r, 0, sizeof(*r));
    if (obj < 0 || obj >= n || t[obj].type != BlJ_Obj) return false;
    char tmp[40];
    if (str_at(text, t, n, obj, "date", tmp, sizeof(tmp)) && date_ok(tmp)) copy(r->date, 11, tmp);
    if (str_at(text, t, n, obj, "title_id", tmp, sizeof(tmp)) && tmp[0]) {
        if (!hex_lower(tmp, 16)) return false;
        memcpy(r->title_id, tmp, 17);
    }
    str_at(text, t, n, obj, "name", r->name, sizeof(r->name));
    str_at(text, t, n, obj, "account", r->account, sizeof(r->account));
    if (str_at(text, t, n, obj, "uid", tmp, sizeof(tmp)) && hex_lower(tmp, 32)) memcpy(r->uid, tmp, 33);
    str_at(text, t, n, obj, "total", r->total, sizeof(r->total));
    int64_t v = -1;
    if (!int_at(text, t, n, obj, "seconds", &v)) {
        if (!int_at(text, t, n, obj, "minutes", &v)) return false;
        v *= 60;
    }
    if (v < 0 || v > MAX_SECONDS) return false;
    r->seconds = (uint32_t)v;
    r->imported = str_at(text, t, n, obj, "source", tmp, sizeof(tmp)) && !strncmp(tmp, "import", 6);
    r->broker = str_at(text, t, n, obj, "via", tmp, sizeof(tmp)) && !strcmp(tmp, "broker");
    return r->title_id[0] || r->name[0] || r->total[0];
}

// The line without its leading spaces, its line end and a trailing comma.
static const char *trim(const char *line, size_t *len)
{
    size_t n = *len;
    while (n && (*line == ' ' || *line == '\t')) line++, n--;
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t')) n--;
    if (n && line[n - 1] == ',') n--;
    *len = n;
    return line;
}

bool sync_ga_row_parse(const char *line, size_t len, SyncGaRow *r)
{
    line = trim(line, &len);
    if (len < 2 || line[0] != '{' || line[len - 1] != '}') return false;
    BlJTok t[ROW_TOKENS];
    const int n = bl_jread_parse(line, len, t, ROW_TOKENS);
    return n >= 1 && row_from(line, t, n, 0, r) && r->date[0];
}

size_t sync_ga_row_write(const SyncGaRow *r, bool with_date, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    if (with_date) bl_json_kstr(&j, "date", r->date);
    if (r->title_id[0]) bl_json_kstr(&j, "title_id", r->title_id);
    if (r->name[0]) bl_json_kstr(&j, "name", r->name);
    if (r->account[0]) bl_json_kstr(&j, "account", r->account);
    if (r->uid[0]) bl_json_kstr(&j, "uid", r->uid);
    bl_json_kint(&j, "seconds", r->seconds);
    if (r->total[0]) bl_json_kstr(&j, "total", r->total);
    if (r->broker) bl_json_kstr(&j, "via", "broker");
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

// ---- PlayGuard's choice ----

const char *sync_ga_mode_name(SyncGaMode m)
{
    switch (m) {
    case SyncGaMode_None: return "none";
    case SyncGaMode_From: return "from";
    case SyncGaMode_All:  return "all";
    default:              return "retained";
    }
}

void sync_ga_choices_parse(SyncGaChoices *c, const char *text, size_t len)
{
    memset(c, 0, sizeof(*c));
    BlJTok t[16 + 8 * SYNC_GROUP_MEMBERS_MAX * 2];
    const int n = bl_jread_parse(text, len, t, (int)(sizeof(t) / sizeof(t[0])));
    if (n < 1 || t[0].type != BlJ_Obj) return;
    if (!schema_known(text, t, n)) {
        c->newer = true;
        return;
    }
    c->valid = true;
    const int list = member(text, t, n, 0, "consoles");
    if (list < 0 || t[list].type != BlJ_Arr) return;
    int i = list + 1;
    for (int k = 0; k < t[list].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
        SyncGaChoice e;
        char mode[12];
        memset(&e, 0, sizeof(e));
        if (c->n >= SYNC_GROUP_MEMBERS_MAX || !str_at(text, t, n, i, "id", e.id, sizeof(e.id)) || !sync_group_console_ok(e.id)) continue;
        if (!str_at(text, t, n, i, "mode", mode, sizeof(mode))) continue;
        if (!strcmp(mode, "none")) e.mode = SyncGaMode_None;
        else if (!strcmp(mode, "all")) e.mode = SyncGaMode_All;
        else if (!strcmp(mode, "from") && date_at(text, t, n, i, "from", e.from) && e.from[0]) e.mode = SyncGaMode_From;
        else continue;   // a mode of a later version: as if there were no entry
        c->c[c->n++] = e;
    }
}

SyncGaMode sync_ga_choice(const SyncGaChoices *c, const char *console, char from[11])
{
    from[0] = '\0';
    for (size_t i = 0; c->valid && i < c->n; i++)
        if (!strcmp(c->c[i].id, console)) {
            copy(from, 11, c->c[i].from);
            return c->c[i].mode;
        }
    return SyncGaMode_Retained;
}

// ---- the request ----

static void kdate(BlJson *j, const char *key, const char *date)
{
    bl_json_kstr_or_null(j, key, date);
}

size_t sync_ga_want_build(const SyncGaWant *w, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_GA_SCHEMA);
    bl_json_kint(&j, "seq", w->seq);
    kdate(&j, "from", w->from);
    kdate(&j, "after", w->after);
    kdate(&j, "until", w->until);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

bool sync_ga_want_parse(SyncGaWant *w, const char *text, size_t len)
{
    memset(w, 0, sizeof(*w));
    BlJTok t[24];
    const int n = bl_jread_parse(text, len, t, 24);
    int64_t seq = 0;
    if (n < 1 || t[0].type != BlJ_Obj || !schema_known(text, t, n)) return false;
    if (!int_at(text, t, n, 0, "seq", &seq) || seq < 1 || seq > UINT32_MAX) return false;
    w->seq = (uint32_t)seq;
    return date_at(text, t, n, 0, "from", w->from) && date_at(text, t, n, 0, "after", w->after) &&
           date_at(text, t, n, 0, "until", w->until);
}

// ---- the index ----

const char *sync_ga_ask_name(SyncGaAskState s)
{
    switch (s) {
    case SyncGaAsk_Asking:    return "asking";
    case SyncGaAsk_Receiving: return "receiving";
    case SyncGaAsk_Done:      return "done";
    case SyncGaAsk_Refused:   return "refused";
    default:                  return "idle";
    }
}

static bool range_ok(const SyncGaRange *r)
{
    return date_ok(r->from) && date_ok(r->to) && strcmp(r->from, r->to) <= 0;
}

// Adds [from, to] to the ranges, joined with the ones it touches (a day apart
// or less). With no slot left the two closest ranges are joined: the days
// between them are then told as held, which the journal says.
static void cover_add(SyncGaIndex *x, const char *from, const char *to)
{
    SyncGaRange add;
    copy(add.from, 11, from);
    copy(add.to, 11, to);
    if (!range_ok(&add)) return;
    SyncGaRange out[SYNC_GA_RANGES + 1];
    size_t n = 0;
    bool placed = false;
    for (size_t i = 0; i < x->n_covered; i++) {
        const SyncGaRange *r = &x->covered[i];
        int gap_before = 0, gap_after = 0;   // days from r's end to add's start, and from add's end to r's start
        sync_week_date_diff(r->to, add.from, &gap_before);
        sync_week_date_diff(add.to, r->from, &gap_after);
        if (gap_before > 1) {            // r is wholly before
            out[n++] = *r;
        } else if (gap_after > 1) {      // r is wholly after
            if (!placed) out[n++] = add, placed = true;
            out[n++] = *r;
        } else {                         // they touch: one range
            if (strcmp(r->from, add.from) < 0) copy(add.from, 11, r->from);
            if (strcmp(r->to, add.to) > 0) copy(add.to, 11, r->to);
        }
    }
    if (!placed) out[n++] = add;
    while (n > SYNC_GA_RANGES) {
        size_t at = 0;
        int best = 0;
        for (size_t i = 0; i + 1 < n; i++) {
            int gap = 0;
            sync_week_date_diff(out[i].to, out[i + 1].from, &gap);
            if (i == 0 || gap < best) best = gap, at = i;
        }
        BL_TRACE(BL_LOG_WARN, TAG, "too many separate periods held: %s..%s and %s..%s are told as one", out[at].from, out[at].to, out[at + 1].from,
                 out[at + 1].to);
        copy(out[at].to, 11, out[at + 1].to);
        memmove(&out[at + 1], &out[at + 2], (n - at - 2) * sizeof(out[0]));
        n--;
    }
    memcpy(x->covered, out, n * sizeof(out[0]));
    x->n_covered = n;
}

// Nothing before `floor` is held any more.
static void cover_trim(SyncGaIndex *x, const char *floor)
{
    size_t n = 0;
    for (size_t i = 0; i < x->n_covered; i++) {
        SyncGaRange r = x->covered[i];
        if (strcmp(r.to, floor) < 0) continue;
        if (strcmp(r.from, floor) < 0) copy(r.from, 11, floor);
        x->covered[n++] = r;
    }
    x->n_covered = n;
}

uint32_t sync_ga_index_days(const SyncGaIndex *x)
{
    uint32_t days = 0;
    for (size_t i = 0; i < x->n_covered; i++) {
        int d = 0;
        if (sync_week_date_diff(x->covered[i].from, x->covered[i].to, &d) && d >= 0) days += (uint32_t)d + 1;
    }
    return days;
}

bool sync_ga_index_covers(const SyncGaIndex *x, const char *date)
{
    for (size_t i = 0; i < x->n_covered; i++)
        if (strcmp(x->covered[i].from, date) <= 0 && strcmp(date, x->covered[i].to) <= 0) return true;
    return false;
}

void sync_ga_index_parse(SyncGaIndex *x, const char *text, size_t len)
{
    memset(x, 0, sizeof(*x));
    BlJTok t[64 + 3 * SYNC_GA_RANGES + 3 * SYNC_GA_SEEN + 32];
    const int n = bl_jread_parse(text, len, t, (int)(sizeof(t) / sizeof(t[0])));
    if (n < 1 || t[0].type != BlJ_Obj) return;
    if (!schema_known(text, t, n)) {
        x->newer = true;
        return;
    }
    x->valid = true;
    const int cov = member(text, t, n, 0, "covered");
    if (cov >= 0 && t[cov].type == BlJ_Arr) {
        int i = cov + 1;
        for (int k = 0; k < t[cov].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
            char a[16], b[16];
            if (t[i].type != BlJ_Arr || t[i].size != 2 || !bl_jread_str(text, &t[i + 1], a, sizeof(a)) ||
                !bl_jread_str(text, &t[i + 2], b, sizeof(b)) || !date_ok(a) || !date_ok(b))
                continue;
            cover_add(x, a, b);
        }
    }
    int64_t v = 0;
    if (int_at(text, t, n, 0, "bytes", &v) && v >= 0 && v <= UINT32_MAX) x->bytes = (uint32_t)v;
    date_at(text, t, n, 0, "kept_from", x->kept_from);
    const int fl = member(text, t, n, 0, "floor");
    if (fl >= 0 && t[fl].type == BlJ_Obj) {
        x->floor_done = bool_at(text, t, n, fl, "done") && date_at(text, t, n, fl, "from", x->floor);
        if (!x->floor_done) x->floor[0] = '\0';
    }
    const int rq = member(text, t, n, 0, "request");
    if (rq >= 0 && t[rq].type == BlJ_Obj) {
        char word[16];
        if (int_at(text, t, n, rq, "seq", &v) && v >= 0 && v <= UINT32_MAX) x->seq = (uint32_t)v;
        if (str_at(text, t, n, rq, "state", word, sizeof(word))) {
            // A request that was on its way is asked again from where it stopped.
            if (!strcmp(word, "asking") || !strcmp(word, "receiving")) x->state = SyncGaAsk_Asking;
            else if (!strcmp(word, "done")) x->state = SyncGaAsk_Done;
            else if (!strcmp(word, "refused")) x->state = SyncGaAsk_Refused;
        }
        x->gap = str_at(text, t, n, rq, "goal", word, sizeof(word)) && !strcmp(word, "gap");
        date_at(text, t, n, rq, "from", x->from);
        date_at(text, t, n, rq, "until", x->until);
        date_at(text, t, n, rq, "first", x->first);
        date_at(text, t, n, rq, "through", x->through);
        if (int_at(text, t, n, rq, "got", &v) && v >= 0 && v <= UINT32_MAX) x->got = (uint32_t)v;
        if (int_at(text, t, n, rq, "of", &v) && v >= 0 && v <= UINT32_MAX) x->of = (uint32_t)v;
    }
    const int seen = member(text, t, n, 0, "seen");
    if (seen >= 0 && t[seen].type == BlJ_Arr) {
        int i = seen + 1;
        size_t at = 0;
        for (int k = 0; k < t[seen].size && i < n && at < SYNC_GA_SEEN; k++, i = bl_jread_skip(t, n, i)) {
            char d[16];
            if (t[i].type != BlJ_Arr || t[i].size != 2 || !bl_jread_str(text, &t[i + 1], d, sizeof(d)) || !date_ok(d) ||
                !bl_jread_int(text, &t[i + 2], &v) || v <= 0 || v > UINT32_MAX)
                continue;
            copy(x->seen[at].date, 11, d);
            x->seen[at++].hash = (uint32_t)v;
        }
    }
}

size_t sync_ga_index_build(const SyncGaIndex *x, const char *console, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_GA_SCHEMA);
    bl_json_kstr(&j, "console", console);
    bl_json_key(&j, "covered");
    bl_json_arr(&j);
    for (size_t i = 0; i < x->n_covered; i++) {
        bl_json_arr(&j);
        bl_json_str(&j, x->covered[i].from);
        bl_json_str(&j, x->covered[i].to);
        bl_json_arr_end(&j);
    }
    bl_json_arr_end(&j);
    bl_json_kint(&j, "days", sync_ga_index_days(x));
    bl_json_kint(&j, "bytes", x->bytes);
    kdate(&j, "kept_from", x->kept_from);
    bl_json_key(&j, "floor");
    bl_json_obj(&j);
    bl_json_kbool(&j, "done", x->floor_done);
    kdate(&j, "from", x->floor);
    bl_json_obj_end(&j);
    bl_json_key(&j, "request");
    bl_json_obj(&j);
    bl_json_kint(&j, "seq", x->seq);
    bl_json_kstr(&j, "state", sync_ga_ask_name(x->state));
    bl_json_kstr(&j, "goal", x->gap ? "gap" : "history");
    kdate(&j, "from", x->from);
    kdate(&j, "until", x->until);
    kdate(&j, "first", x->first);
    kdate(&j, "through", x->through);
    bl_json_kint(&j, "got", x->got);
    bl_json_kint(&j, "of", x->of);
    bl_json_obj_end(&j);
    bl_json_key(&j, "seen");
    bl_json_arr(&j);
    for (size_t i = 0; i < SYNC_GA_SEEN; i++) {
        if (!x->seen[i].date[0]) continue;
        bl_json_arr(&j);
        bl_json_str(&j, x->seen[i].date);
        bl_json_uint(&j, x->seen[i].hash);
        bl_json_arr_end(&j);
    }
    bl_json_arr_end(&j);
    bl_json_obj_end(&j);
    return bl_json_end(&j);
}

// ---- files ----

static void path_of(char out[PATH_BUF], const char *dir, const char *name)
{
    snprintf(out, PATH_BUF, "%.*s/%.20s", SYNC_GA_PATH - 1, dir, name);
}

static void year_path(char out[PATH_BUF], const char *dir, int year)
{
    snprintf(out, PATH_BUF, "%.*s/%04d.json", SYNC_GA_PATH - 1, dir, year % 10000);
}

// A file to write, made with the rights the library's other files have
// (fopen alone would leave them to the process's mask).
static FILE *open_write(const char *path, bool append)
{
    const int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, append ? "ab" : "wb");
    if (!f) close(fd);
    return f;
}

// The folder of a console under `root`. Its name is written from the id's
// value, not from its text: nothing that came from a file or from the broker
// reaches a path as it was received. `console` passed sync_group_console_ok.
static void console_dir(char *out, size_t cap, const char *root, const char *console)
{
    const unsigned long id = strtoul(console, NULL, 16);
    snprintf(out, cap, "%.*s/%08lx", (int)(cap - SYNC_ID_LEN - 2), root, id & 0xfffffffful);
}

// The file, or its whole new text when a replacement was cut between the two renames.
static FILE *open_read(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f) return f;
    char tmp[PATH_BUF + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    return fopen(tmp, "rb");
}

// "<path>.part", whole and on the card, takes the file's place (FAT: no
// rename over a file, so it goes through "<path>.tmp", always a whole file).
static bool put_in_place(const char *path)
{
    char tmp[PATH_BUF + 8], part[PATH_BUF + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    snprintf(part, sizeof(part), "%s.part", path);
    remove(tmp);
    if (rename(part, tmp) != 0) {
        remove(part);
        return false;
    }
    remove(path);
    return rename(tmp, path) == 0;
}

static bool close_synced(FILE *f)
{
    const bool ok = fflush(f) == 0 && fsync(fileno(f)) == 0 && !ferror(f);
    return fclose(f) == 0 && ok;
}

static bool write_whole(const char *path, const char *text, size_t len)
{
    char part[PATH_BUF + 8];
    snprintf(part, sizeof(part), "%s.part", path);
    FILE *f = open_write(part, false);
    if (!f) return false;
    const bool ok = fwrite(text, 1, len, f) == len;
    if (!close_synced(f) || !ok) {
        remove(part);
        return false;
    }
    return put_in_place(path);
}

static size_t read_whole(const char *path, char *out, size_t cap)
{
    FILE *f = open_read(path);
    if (!f) return 0;
    const size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    return n;
}

// One line into `buf` ('\0' ended, its line end kept). 0: the end of the
// file; 2: a line longer than the buffer, passed over whole.
static int read_line(FILE *f, char *buf, size_t cap, size_t *len)
{
    if (!fgets(buf, (int)cap, f)) return 0;
    *len = strlen(buf);
    if (*len && buf[*len - 1] != '\n' && !feof(f)) {
        int c;
        while ((c = fgetc(f)) != EOF && c != '\n') {}
        return 2;
    }
    return 1;
}

// "NNNN.json" in the range of years: its year, else 0.
static int year_file(const char *name)
{
    if (strlen(name) != 9 || strcmp(name + 4, ".json")) return 0;
    int y = 0;
    for (int i = 0; i < 4; i++) {
        if (name[i] < '0' || name[i] > '9') return 0;
        y = y * 10 + (name[i] - '0');
    }
    return y >= SYNC_GA_YEAR_MIN && y <= SYNC_GA_YEAR_MAX ? y : 0;
}

static bool year_bit(const uint8_t *bits, int year)
{
    const int k = year - SYNC_GA_YEAR_MIN;
    return (bits[k / 8] >> (k % 8)) & 1;
}

// The year files of `dir`, and their size together.
static void years_in(const char *dir, uint8_t bits[(SYNC_GA_YEAR_MAX - SYNC_GA_YEAR_MIN) / 8 + 1], uint32_t *bytes)
{
    memset(bits, 0, (SYNC_GA_YEAR_MAX - SYNC_GA_YEAR_MIN) / 8 + 1);
    if (bytes) *bytes = 0;
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        const int y = year_file(e->d_name);
        if (!y) continue;
        bits[(y - SYNC_GA_YEAR_MIN) / 8] |= (uint8_t)(1u << ((y - SYNC_GA_YEAR_MIN) % 8));
        if (bytes) {
            char path[PATH_BUF];
            struct stat st;
            year_path(path, dir, y);
            if (stat(path, &st) == 0) *bytes += (uint32_t)st.st_size;
        }
    }
    closedir(d);
}

// ---- the store ----

bool sync_ga_store_usable(const SyncGaStore *s)
{
    return s->dir[0] && !s->index.newer;
}

// The marker that opens a day in pending.jsonl: {"day":"2026-03-05","rows":3,"via":"broker"}.
static bool marker_parse(const char *line, size_t len, char date[11], uint32_t *rows, bool *broker)
{
    line = trim(line, &len);
    if (len < 2 || line[0] != '{') return false;
    BlJTok t[12];
    const int n = bl_jread_parse(line, len, t, 12);
    char d[16], via[12];
    int64_t k = -1;
    if (n < 1 || !str_at(line, t, n, 0, "day", d, sizeof(d)) || !date_ok(d) || !int_at(line, t, n, 0, "rows", &k) || k < 0) return false;
    copy(date, 11, d);
    *rows = (uint32_t)k;
    *broker = str_at(line, t, n, 0, "via", via, sizeof(via)) && !strcmp(via, "broker");
    return true;
}

void sync_ga_store_open(SyncGaStore *s, const char *root, const char *console, uint64_t now_ms)
{
    memset(s, 0, sizeof(*s));
    if (!sync_group_console_ok(console)) return;
    if (strlen(root) + 1 + SYNC_ID_LEN >= sizeof(s->dir)) return;
    mkdir(root, 0777);
    console_dir(s->dir, sizeof(s->dir), root, console);
    mkdir(s->dir, 0777);
    memcpy(s->console, console, SYNC_ID_LEN + 1);
    char path[PATH_BUF], text[3072];
    path_of(path, s->dir, "index.json");
    const size_t n = read_whole(path, text, sizeof(text));
    sync_ga_index_parse(&s->index, text, n);
    if (s->index.newer) {
        BL_TRACE(BL_LOG_WARN, TAG, "what is kept of console ..%s is of a newer version: left alone, nothing is taken from it", SYNC_GROUP_TAIL(console));
        return;
    }
    if (n && !s->index.valid) BL_TRACE(BL_LOG_WARN, TAG, "the index of console ..%s is not readable (%u B): started again", SYNC_GROUP_TAIL(console), (unsigned)n);
    s->index.valid = true;
    // A day that was coming in pages is asked for again; what waited is put away soon.
    path_of(path, s->dir, "day.part");
    remove(path);
    path_of(path, s->dir, "pending.jsonl");
    FILE *f = fopen(path, "rb");
    if (f) {
        fclose(f);
        s->pending_days = 1;   // counted for good when it is put away
    }
    s->pending_at_ms = s->heard_ms = now_ms;
    s->want_dirty = true;
    BL_TRACE(BL_LOG_DEBUG, TAG, "store of console ..%s opened: %u day(s) held in %u period(s), %u B, request %s (seq %u)%s", SYNC_GROUP_TAIL(console),
             (unsigned)sync_ga_index_days(&s->index), (unsigned)s->index.n_covered, (unsigned)s->index.bytes, sync_ga_ask_name(s->index.state),
             (unsigned)s->index.seq, s->pending_days ? ", days were left waiting" : "");
}

bool sync_ga_store_erase(const char *root, const char *console)
{
    if (!sync_group_console_ok(console)) return false;
    char dir[SYNC_GA_PATH], path[SYNC_GA_PATH + 300];
    if (strlen(root) + 1 + SYNC_ID_LEN >= sizeof(dir)) return false;
    console_dir(dir, sizeof(dir), root, console);
    DIR *d = opendir(dir);
    if (!d) return false;
    unsigned files = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (remove(path) == 0) files++;
    }
    closedir(d);
    const bool gone = rmdir(dir) == 0;
    BL_TRACE(gone ? BL_LOG_INFO : BL_LOG_WARN, TAG, "what was kept of console ..%s is erased: %u file(s)%s", SYNC_GROUP_TAIL(console), files,
             gone ? "" : ", the folder could not be removed");
    return gone;
}

bool sync_ga_store_save(SyncGaStore *s)
{
    if (!sync_ga_store_usable(s)) return false;
    char path[PATH_BUF], text[3072];
    path_of(path, s->dir, "index.json");
    const size_t n = sync_ga_index_build(&s->index, s->console, text, sizeof(text));
    const bool ok = n && write_whole(path, text, n);
    BL_TRACE(ok ? BL_LOG_VERBOSE : BL_LOG_ERROR, TAG, "index of console ..%s %s (%u B)", SYNC_GROUP_TAIL(s->console), ok ? "written" : "could not be written",
             (unsigned)n);
    return ok;
}

static FILE *pending_open(const SyncGaStore *s)
{
    char path[PATH_BUF];
    path_of(path, s->dir, "pending.jsonl");
    return open_write(path, true);
}

static void seen_note(SyncGaIndex *x, const char *date, uint32_t hash)
{
    size_t at = 0;
    for (size_t i = 0; i < SYNC_GA_SEEN; i++) {
        if (!strcmp(x->seen[i].date, date)) {
            at = i;
            break;
        }
        // Else the free slot, else the oldest day.
        if (!x->seen[i].date[0] ? x->seen[at].date[0] != '\0' : (x->seen[at].date[0] && strcmp(x->seen[i].date, x->seen[at].date) < 0)) at = i;
    }
    copy(x->seen[at].date, 11, date);
    x->seen[at].hash = hash;
}

bool sync_ga_store_day(SyncGaStore *s, SyncGaWork *w, const char *text, size_t len, uint64_t now_ms)
{
    if (!sync_ga_store_usable(s) || !len) return false;
    const BlJTok *t = w->toks;
    const int n = bl_jread_parse(text, len, w->toks, SYNC_GA_TOKENS);
    if (n == -2) {
        BL_TRACE(BL_LOG_WARN, TAG, "a day of console ..%s has too many games for this version (%u B): not kept", SYNC_GROUP_TAIL(s->console), (unsigned)len);
        return false;
    }
    char date[11];
    if (n < 1 || t[0].type != BlJ_Obj || !schema_known(text, t, n) || !bool_at(text, t, n, 0, "final") || !date_at(text, t, n, 0, "local_date", date) ||
        !date[0]) {
        BL_TRACE(BL_LOG_DEBUG, TAG, "a day of console ..%s is not one this version reads (%u B): not kept", SYNC_GROUP_TAIL(s->console), (unsigned)len);
        return false;
    }
    const uint32_t hash = fnv(text, len);
    for (size_t i = 0; i < SYNC_GA_SEEN; i++)
        if (!strcmp(s->index.seen[i].date, date) && s->index.seen[i].hash == hash) {
            BL_TRACE(BL_LOG_VERBOSE, TAG, "day %s of console ..%s: the same as the one kept", date, SYNC_GROUP_TAIL(s->console));
            return false;
        }
    FILE *f = pending_open(s);
    if (!f) {
        BL_TRACE(BL_LOG_ERROR, TAG, "day %s of console ..%s cannot be kept: the card refuses the file", date, SYNC_GROUP_TAIL(s->console));
        return false;
    }
    // Two turns over the lists: the rows are counted for the marker, then written.
    uint32_t rows = 0;
    for (int turn = 0; turn < 2; turn++) {
        if (turn == 1) fprintf(f, "{\"day\":\"%s\",\"rows\":%u,\"via\":\"broker\"}\n", date, (unsigned)rows);
        static const struct {
            const char *list, *id, *total;
            size_t      digits;
        } LISTS[] = { { "per_app", "app_id", "", 16 }, { "per_account", "uid", "account", 32 } };
        for (size_t l = 0; l < 2; l++) {
            const int list = member(text, t, n, 0, LISTS[l].list);
            if (list < 0 || t[list].type != BlJ_Arr) continue;
            int i = list + 1;
            for (int k = 0; k < t[list].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
                SyncGaRow r;
                char id[40];
                int64_t sec = -1;
                memset(&r, 0, sizeof(r));
                if (!str_at(text, t, n, i, LISTS[l].id, id, sizeof(id)) || !hex_lower(id, LISTS[l].digits) || !int_at(text, t, n, i, "s", &sec) || sec < 0 ||
                    sec > MAX_SECONDS)
                    continue;
                if (turn == 0) {
                    rows++;
                    continue;
                }
                copy(r.date, 11, date);
                copy(l == 0 ? r.title_id : r.uid, l == 0 ? sizeof(r.title_id) : sizeof(r.uid), id);
                copy(r.total, sizeof(r.total), LISTS[l].total);
                r.seconds = (uint32_t)sec;
                r.broker = true;
                if (sync_ga_row_write(&r, true, w->out, sizeof(w->out))) fprintf(f, "%s\n", w->out);
            }
        }
        int64_t hb = 0;
        if (int_at(text, t, n, 0, "homebrew_s", &hb) && hb > 0 && hb <= MAX_SECONDS) {
            if (turn == 0) rows++;
            else fprintf(f, "{\"date\":\"%s\",\"seconds\":%u,\"total\":\"homebrew\",\"via\":\"broker\"}\n", date, (unsigned)hb);
        }
    }
    if (!close_synced(f)) {
        BL_TRACE(BL_LOG_ERROR, TAG, "day %s of console ..%s was cut short on the card: it comes again", date, SYNC_GROUP_TAIL(s->console));
        return false;
    }
    seen_note(&s->index, date, hash);
    s->pending_days++;
    s->pending_at_ms = now_ms;
    BL_TRACE(BL_LOG_DEBUG, TAG, "day %s of console ..%s taken from the broker: %u row(s), %u B; %u day(s) wait to be put away", date, SYNC_GROUP_TAIL(s->console),
             (unsigned)rows, (unsigned)len, (unsigned)s->pending_days);
    return true;
}

// The rows of a `days` message into `f`, each with the day's date. Returns how many.
static uint32_t rows_out(FILE *f, SyncGaWork *w, const char *text, int n, int rows, const char *date)
{
    const BlJTok *t = w->toks;
    uint32_t count = 0;
    if (rows < 0 || t[rows].type != BlJ_Arr) return 0;
    int i = rows + 1;
    for (int k = 0; k < t[rows].size && i < n; k++, i = bl_jread_skip(t, n, i)) {
        SyncGaRow r;
        if (!row_from(text, t, n, i, &r) || r.total[0]) continue;
        copy(r.date, 11, date);
        r.broker = false;
        if (!sync_ga_row_write(&r, true, w->out, sizeof(w->out))) continue;
        if (f) fprintf(f, "%s\n", w->out);
        count++;
    }
    return count;
}

SyncGaDays sync_ga_store_days(SyncGaStore *s, SyncGaWork *w, const char *text, size_t len, uint64_t now_ms)
{
    if (!sync_ga_store_usable(s) || !len) return SyncGaDays_Ignored;
    SyncGaIndex *x = &s->index;
    const BlJTok *t = w->toks;
    const int n = bl_jread_parse(text, len, w->toks, SYNC_GA_TOKENS);
    int64_t seq = 0, v = 0;
    if (n < 1 || t[0].type != BlJ_Obj || !schema_known(text, t, n) || !int_at(text, t, n, 0, "seq", &seq)) {
        BL_TRACE(BL_LOG_DEBUG, TAG, "a message of console ..%s's answer is not one this version reads (%u B)", SYNC_GROUP_TAIL(s->console), (unsigned)len);
        return SyncGaDays_Ignored;
    }
    if ((x->state != SyncGaAsk_Asking && x->state != SyncGaAsk_Receiving) || (uint32_t)seq != x->seq) {
        BL_TRACE(BL_LOG_VERBOSE, TAG, "a message of console ..%s for request %u: not the one in progress (%u, %s)", SYNC_GROUP_TAIL(s->console), (unsigned)seq,
                 (unsigned)x->seq, sync_ga_ask_name(x->state));
        return SyncGaDays_Ignored;
    }
    s->heard_ms = now_ms;
    char path[PATH_BUF];
    path_of(path, s->dir, "day.part");
    if (bool_at(text, t, n, 0, "done")) {
        remove(path);
        s->open_date[0] = '\0';
        s->want_dirty = true;
        if (bool_at(text, t, n, 0, "refused")) {
            x->state = SyncGaAsk_Refused;
            BL_TRACE(BL_LOG_INFO, TAG, "console ..%s does not give its play time: its history is not taken", SYNC_GROUP_TAIL(s->console));
            sync_ga_store_save(s);
            return SyncGaDays_Refused;
        }
        if (int_at(text, t, n, 0, "n", &v) && v >= 0 && v <= UINT32_MAX) x->got = (uint32_t)v;
        if (int_at(text, t, n, 0, "of", &v) && v >= 0 && v <= UINT32_MAX) x->of = (uint32_t)v;
        x->state = SyncGaAsk_Done;
        if (!x->gap) {
            x->floor_done = true;
            copy(x->floor, 11, x->from);
        }
        s->fold_now = true;
        BL_TRACE(BL_LOG_INFO, TAG, "console ..%s has sent all it had: %u day(s)", SYNC_GROUP_TAIL(s->console), (unsigned)x->got);
        return SyncGaDays_Done;
    }
    char date[11];
    int64_t page = 0;
    if (!date_at(text, t, n, 0, "date", date) || !date[0] || !int_at(text, t, n, 0, "page", &page) || page < 0) {
        BL_TRACE(BL_LOG_DEBUG, TAG, "a day of console ..%s's answer has no date or page: passed over", SYNC_GROUP_TAIL(s->console));
        return SyncGaDays_Ignored;
    }
    const bool last = bool_at(text, t, n, 0, "last");
    const int rows = member(text, t, n, 0, "rows");
    if (x->state == SyncGaAsk_Asking) BL_TRACE(BL_LOG_INFO, TAG, "console ..%s answers request %u", SYNC_GROUP_TAIL(s->console), (unsigned)x->seq);
    x->state = SyncGaAsk_Receiving;
    if (int_at(text, t, n, 0, "n", &v) && v >= 0 && v <= UINT32_MAX) x->got = (uint32_t)v;
    if (int_at(text, t, n, 0, "of", &v) && v >= 0 && v <= UINT32_MAX) x->of = (uint32_t)v;
    if (page > 0 && (strcmp(s->open_date, date) || page != s->open_page + 1)) {
        // A page was lost: the day is not whole, and is asked for again with the rest.
        BL_TRACE(BL_LOG_WARN, TAG, "page %d of day %s of console ..%s came without the one before: the day is asked for again", (int)page, date,
                 SYNC_GROUP_TAIL(s->console));
        remove(path);
        s->open_date[0] = '\0';
        s->heard_ms = now_ms > SYNC_GA_STALL_MS ? now_ms - SYNC_GA_STALL_MS : 0;
        return SyncGaDays_Ignored;
    }
    if (page == 0 && last) {   // the usual day: one message
        remove(path);
        s->open_date[0] = '\0';
        FILE *f = pending_open(s);
        if (!f) return SyncGaDays_Ignored;
        const uint32_t count = rows_out(NULL, w, text, n, rows, date);
        fprintf(f, "{\"day\":\"%s\",\"rows\":%u,\"via\":\"history\"}\n", date, (unsigned)count);
        rows_out(f, w, text, n, rows, date);
        if (!close_synced(f)) return SyncGaDays_Ignored;
        s->pending_days++;
        s->pending_at_ms = now_ms;
        BL_TRACE(BL_LOG_VERBOSE, TAG, "day %s of console ..%s's history: %u row(s), %u of %u", date, SYNC_GROUP_TAIL(s->console), (unsigned)count, (unsigned)x->got,
                 (unsigned)x->of);
        return SyncGaDays_Day;
    }
    FILE *part = open_write(path, page != 0);
    if (!part) return SyncGaDays_Ignored;
    const uint32_t count = rows_out(part, w, text, n, rows, date);
    if (!close_synced(part)) return SyncGaDays_Ignored;
    copy(s->open_date, 11, date);
    s->open_page = (int)page;
    s->open_rows = page == 0 ? count : s->open_rows + count;
    BL_TRACE(BL_LOG_VERBOSE, TAG, "day %s of console ..%s's history, page %d: %u row(s)%s", date, SYNC_GROUP_TAIL(s->console), (int)page, (unsigned)count,
             last ? ", the last" : "");
    if (!last) return SyncGaDays_Page;
    // The whole day, from its pages to what waits.
    FILE *f = pending_open(s);
    part = fopen(path, "rb");
    bool ok = f && part;
    if (ok) {
        fprintf(f, "{\"day\":\"%s\",\"rows\":%u,\"via\":\"history\"}\n", date, (unsigned)s->open_rows);
        size_t l;
        for (int rc; (rc = read_line(part, w->line, sizeof(w->line), &l)) != 0;)
            if (rc == 1) fwrite(w->line, 1, l, f);
    }
    if (part) fclose(part);
    if (f) ok = close_synced(f) && ok;
    remove(path);
    s->open_date[0] = '\0';
    if (!ok) return SyncGaDays_Ignored;
    s->pending_days++;
    s->pending_at_ms = now_ms;
    return SyncGaDays_Day;
}

static bool raw_store(SyncGaStore *s, const char *name, uint32_t *hash, const char *text, size_t len)
{
    if (!sync_ga_store_usable(s)) return false;
    char path[PATH_BUF];
    path_of(path, s->dir, name);
    if (!len) {
        *hash = 0;
        const bool gone = remove(path) == 0;
        if (gone) BL_TRACE(BL_LOG_DEBUG, TAG, "%s of console ..%s was cleared: removed", name, SYNC_GROUP_TAIL(s->console));
        return gone;
    }
    const uint32_t h = fnv(text, len);
    if (h == *hash) return false;
    if (!write_whole(path, text, len)) {
        BL_TRACE(BL_LOG_ERROR, TAG, "%s of console ..%s could not be written (%u B)", name, SYNC_GROUP_TAIL(s->console), (unsigned)len);
        return false;
    }
    *hash = h;
    BL_TRACE(BL_LOG_DEBUG, TAG, "%s of console ..%s kept (%u B)", name, SYNC_GROUP_TAIL(s->console), (unsigned)len);
    return true;
}

bool sync_ga_store_names(SyncGaStore *s, const char *text, size_t len)
{
    return raw_store(s, "names.json", &s->names_hash, text, len);
}

bool sync_ga_store_today(SyncGaStore *s, const char *text, size_t len, uint64_t now_ms, uint64_t every_ms)
{
    if (len && every_ms && s->today_at_ms && now_ms - s->today_at_ms < every_ms) return false;
    if (!raw_store(s, "today.json", &s->today_hash, text, len)) return false;
    s->today_at_ms = now_ms ? now_ms : 1;
    return true;
}

// ---- putting away ----

bool sync_ga_store_fold_due(const SyncGaStore *s, uint64_t now_ms)
{
    if (!sync_ga_store_usable(s) || now_ms < s->retry_ms) return false;
    if (s->fold_now) return true;
    return s->pending_days && (s->pending_days >= SYNC_GA_FOLD_DAYS || now_ms - s->pending_at_ms >= SYNC_GA_QUIET_MS);
}

static int date_slot(const SyncGaWork *w, const char *date)
{
    for (size_t i = 0; i < w->n_dates; i++)
        if (!strcmp(w->dates[i].date, date)) return (int)i;
    return -1;
}

// What waits, block by block: for each day the last block that came whole.
static void pending_scan(const SyncGaStore *s, SyncGaWork *w)
{
    w->n_dates = 0;
    char path[PATH_BUF];
    path_of(path, s->dir, "pending.jsonl");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    uint16_t block = 0;
    char cur[11] = "";
    uint32_t expect = 0, count = 0, lost = 0;
    bool broker = false, bad = false;
    size_t len;
    int rc = 1;
    for (;;) {
        char date[11];
        uint32_t rows = 0;
        bool via = false, marker = false;
        rc = read_line(f, w->line, sizeof(w->line), &len);
        if (rc == 1) marker = marker_parse(w->line, len, date, &rows, &via);
        if (rc == 0 || marker) {
            // The block before is closed: whole when it has the rows its marker told.
            if (cur[0] && !bad && count == expect) {
                int at = date_slot(w, cur);
                if (at < 0 && w->n_dates < SYNC_GA_FOLD_DATES) {
                    at = (int)w->n_dates++;
                    memset(&w->dates[at], 0, sizeof(w->dates[at]));
                    copy(w->dates[at].date, 11, cur);
                    w->dates[at].broker = true;   // until a block of the history comes
                }
                // The other console's history is not replaced by what the broker has of the same day.
                if (at >= 0 && !(broker && !w->dates[at].broker && w->dates[at].block)) {
                    w->dates[at].block = block;
                    w->dates[at].broker = broker;
                } else if (at < 0) {
                    lost++;
                }
            } else if (cur[0]) {
                lost++;
            }
            if (rc == 0) break;
            block++;
            copy(cur, 11, date);
            expect = rows;
            count = 0;
            broker = via;
            bad = false;
            continue;
        }
        SyncGaRow r;
        if (rc == 1 && sync_ga_row_parse(w->line, len, &r) && !strcmp(r.date, cur)) count++;
        else bad = bad || rc == 2 || len > 2;
    }
    fclose(f);
    if (lost) BL_TRACE(BL_LOG_WARN, TAG, "%u day(s) of console ..%s that waited were cut short or too many: they come again", (unsigned)lost, SYNC_GROUP_TAIL(s->console));
}

// One year file written again: the rows kept (not replaced, not older than
// `floor`), then, `with_pending`, the ones that wait for that year.
// 0 done, 1 the file is of a newer version (left alone), -1 the card refused.
static int fold_year(SyncGaStore *s, SyncGaWork *w, int year, const char *floor, bool with_pending)
{
    char path[PATH_BUF], part[PATH_BUF + 8], pend[PATH_BUF];
    year_path(path, s->dir, year);
    snprintf(part, sizeof(part), "%s.part", path);
    path_of(pend, s->dir, "pending.jsonl");
    size_t len;
    FILE *old = open_read(path);
    long rows_pos = -1;
    if (old) {
        // The head: everything up to the line that opens the rows, kept as written.
        int64_t schema = 1;
        for (int i = 0, rc; i < HEAD_LINES && rows_pos < 0 && (rc = read_line(old, w->line, sizeof(w->line), &len)) != 0; i++) {
            if (rc != 1) break;
            const char *p = strstr(w->line, "\"schema\"");
            if (p && (p = strchr(p, ':'))) schema = strtol(p + 1, NULL, 10);
            size_t l = len;
            const char *body = trim(w->line, &l);
            if (strstr(body, "\"rows\"") == body) {
                if (!l || body[l - 1] != '[') break;   // rows on the same line: not a file written here
                rows_pos = ftell(old);
            }
        }
        if (schema > SYNC_GA_SCHEMA) {
            fclose(old);
            BL_TRACE(BL_LOG_WARN, TAG, "%04d.json of console ..%s is of a newer version: left alone, its days are not put away", year, SYNC_GROUP_TAIL(s->console));
            return 1;
        }
        if (rows_pos < 0) {
            fclose(old);
            old = NULL;
            char bad[PATH_BUF + 8];
            snprintf(bad, sizeof(bad), "%s.bad", path);
            remove(bad);
            rename(path, bad);
            BL_TRACE(BL_LOG_WARN, TAG, "%04d.json of console ..%s is damaged: put aside as .bad, the year starts again", year, SYNC_GROUP_TAIL(s->console));
        }
    }
    // A day of the broker does not take the place of rows that came from the other console's history.
    if (old && with_pending) {
        bool any = false;
        for (size_t i = 0; i < w->n_dates; i++) any = any || (w->dates[i].broker && year_of(w->dates[i].date) == year);
        fseek(old, rows_pos, SEEK_SET);
        for (int rc; any && (rc = read_line(old, w->line, sizeof(w->line), &len)) != 0;) {
            SyncGaRow r;
            if (rc != 1 || !sync_ga_row_parse(w->line, len, &r) || r.broker) continue;
            const int at = date_slot(w, r.date);
            if (at >= 0 && w->dates[at].broker && !w->dates[at].keep_old) {
                w->dates[at].keep_old = true;
                BL_TRACE(BL_LOG_VERBOSE, TAG, "day %s of console ..%s is held from its history: the broker's is passed over", r.date, SYNC_GROUP_TAIL(s->console));
            }
        }
    }
    FILE *out = open_write(part, false);
    if (!out) {
        if (old) fclose(old);
        return -1;
    }
    if (old) {
        fseek(old, 0, SEEK_SET);
        char end = '\0';
        for (long left = rows_pos; left > 0;) {
            const size_t got = fread(w->line, 1, left < (long)sizeof(w->line) ? (size_t)left : sizeof(w->line), old);
            if (!got) break;
            fwrite(w->line, 1, got, out);
            end = w->line[got - 1];
            left -= (long)got;
        }
        // The head ends with its line end; the rows follow without one before the first.
        if (end == '\n') fseek(out, -1, SEEK_CUR);
    } else {
        fprintf(out, "{\n \"schema\": %d,\n \"source\": \"console:%s\",\n \"rows\": [", SYNC_GA_SCHEMA, s->console);
    }
    uint32_t kept = 0, added = 0, dropped = 0;
    if (old) {
        fseek(old, rows_pos, SEEK_SET);
        for (int rc; (rc = read_line(old, w->line, sizeof(w->line), &len)) != 0;) {
            SyncGaRow r;
            if (rc != 1 || !sync_ga_row_parse(w->line, len, &r)) {
                dropped += rc == 2;
                continue;
            }
            const int at = with_pending ? date_slot(w, r.date) : -1;
            if ((at >= 0 && !w->dates[at].keep_old) || (floor[0] && strcmp(r.date, floor) < 0)) {
                dropped++;
                continue;
            }
            size_t l = len;
            const char *body = trim(w->line, &l);
            fprintf(out, "%s\n  %.*s", kept + added ? "," : "", (int)l, body);
            kept++;
        }
        fclose(old);
    }
    if (with_pending) {
        FILE *p = fopen(pend, "rb");
        uint16_t block = 0;
        bool take = false;
        for (int rc; p && (rc = read_line(p, w->line, sizeof(w->line), &len)) != 0;) {
            char date[11];
            uint32_t rows;
            bool via;
            if (rc != 1) continue;
            if (marker_parse(w->line, len, date, &rows, &via)) {
                block++;
                const int at = date_slot(w, date);
                take = at >= 0 && w->dates[at].block == block && !w->dates[at].keep_old && year_of(date) == year && !(floor[0] && strcmp(date, floor) < 0);
                continue;
            }
            if (!take) continue;
            size_t l = len;
            const char *body = trim(w->line, &l);
            if (l < 2) continue;
            fprintf(out, "%s\n  %.*s", kept + added ? "," : "", (int)l, body);
            added++;
        }
        if (p) fclose(p);
    }
    fprintf(out, "\n ]\n}\n");
    if (!close_synced(out)) {
        remove(part);
        return -1;
    }
    BL_TRACE(BL_LOG_DEBUG, TAG, "%04d.json of console ..%s: %u row(s) kept, %u added, %u left out", year, SYNC_GROUP_TAIL(s->console), (unsigned)kept,
             (unsigned)added, (unsigned)dropped);
    if (kept + added == 0) {   // nothing of that year any more: no empty file is kept
        remove(part);
        remove(path);
        return 0;
    }
    return put_in_place(path) ? 0 : -1;
}

static void bytes_refresh(SyncGaStore *s)
{
    uint8_t years[(SYNC_GA_YEAR_MAX - SYNC_GA_YEAR_MIN) / 8 + 1];
    years_in(s->dir, years, &s->index.bytes);
}

bool sync_ga_store_fold(SyncGaStore *s, SyncGaWork *w, const char *floor, uint64_t now_ms)
{
    if (!sync_ga_store_usable(s)) return true;
    SyncGaIndex *x = &s->index;
    if (!floor) floor = "";
    char pend[PATH_BUF];
    path_of(pend, s->dir, "pending.jsonl");
    pending_scan(s, w);
    // Each year the days that wait belong to.
    for (size_t i = 0; i < w->n_dates; i++) {
        const int year = year_of(w->dates[i].date);
        bool before = false;
        for (size_t k = 0; k < i; k++) before = before || year_of(w->dates[k].date) == year;
        if (before) continue;
        const int rc = fold_year(s, w, year, floor, true);
        if (rc < 0) {
            s->retry_ms = now_ms + 60000ULL;
            BL_TRACE(BL_LOG_ERROR, TAG, "%04d.json of console ..%s could not be written: the days wait, tried again in a minute", year, SYNC_GROUP_TAIL(s->console));
            return false;
        }
        for (size_t k = 0; rc == 1 && k < w->n_dates; k++)
            if (year_of(w->dates[k].date) == year) w->dates[k].dropped = true;
    }
    // What is held now. A day of the broker that comes long after the last
    // one held leaves days between that only the other console still has.
    char last_held[11] = "", first_broker[11] = "", lo[11] = "", hi[11] = "";
    if (x->n_covered) copy(last_held, 11, x->covered[x->n_covered - 1].to);
    unsigned from_broker = 0, from_history = 0;
    for (size_t i = 0; i < w->n_dates; i++) {
        const char *d = w->dates[i].date;
        if (w->dates[i].dropped || (floor[0] && strcmp(d, floor) < 0)) continue;
        if (w->dates[i].broker) {
            from_broker++;
            cover_add(x, d, d);
            if (!first_broker[0] || strcmp(d, first_broker) < 0) copy(first_broker, 11, d);
        } else {
            from_history++;
            if (!lo[0] || strcmp(d, lo) < 0) copy(lo, 11, d);
            if (!hi[0] || strcmp(d, hi) > 0) copy(hi, 11, d);
        }
    }
    if (hi[0]) {
        // The answer comes in order: every day from its first one to this one
        // was looked at by the other console, the days without a row too.
        if (!x->first[0] || strcmp(lo, x->first) < 0) copy(x->first, 11, lo);
        if (strcmp(hi, x->through) > 0) copy(x->through, 11, hi);
        cover_add(x, x->first, x->through);
    }
    const bool asking = x->state == SyncGaAsk_Asking || x->state == SyncGaAsk_Receiving;
    int gap = 0;
    if (!asking && last_held[0] && first_broker[0] && sync_week_date_diff(last_held, first_broker, &gap) && gap > 1) {
        x->seq++;
        x->state = SyncGaAsk_Asking;
        x->gap = true;
        sync_week_date_add(last_held, 1, x->from);
        sync_week_date_add(first_broker, -1, x->until);
        x->first[0] = x->through[0] = '\0';
        x->got = x->of = 0;
        s->heard_ms = now_ms;
        s->want_dirty = true;
        BL_TRACE(BL_LOG_INFO, TAG, "console ..%s was away %d day(s) the broker no longer has: asked for (%s to %s, request %u)", SYNC_GROUP_TAIL(s->console), gap - 1,
                 x->from, x->until, (unsigned)x->seq);
    }
    if (floor[0]) cover_trim(x, floor);
    bytes_refresh(s);
    const unsigned waited = s->pending_days;
    if (!sync_ga_store_save(s)) {
        s->retry_ms = now_ms + 60000ULL;
        return false;
    }
    remove(pend);
    s->pending_days = 0;
    s->fold_now = false;
    if (waited || from_broker || from_history)
        BL_TRACE(BL_LOG_INFO, TAG, "console ..%s: %u day(s) put away (%u from the broker, %u from its history); %u day(s) held, %u B", SYNC_GROUP_TAIL(s->console),
                 from_broker + from_history, from_broker, from_history, (unsigned)sync_ga_index_days(x), (unsigned)x->bytes);
    return true;
}

bool sync_ga_store_trim(SyncGaStore *s, SyncGaWork *w, const char *floor)
{
    if (!sync_ga_store_usable(s)) return false;
    SyncGaIndex *x = &s->index;
    if (!floor) floor = "";
    if (!strcmp(x->kept_from, floor)) return false;
    const bool later = floor[0] && (!x->kept_from[0] || strcmp(floor, x->kept_from) > 0);
    copy(x->kept_from, 11, floor);
    if (later) {
        uint8_t years[(SYNC_GA_YEAR_MAX - SYNC_GA_YEAR_MIN) / 8 + 1];
        years_in(s->dir, years, NULL);
        const int fy = year_of(floor);
        w->n_dates = 0;
        for (int y = SYNC_GA_YEAR_MIN; y <= fy && y <= SYNC_GA_YEAR_MAX; y++) {
            if (!year_bit(years, y)) continue;
            if (y < fy) {
                char path[PATH_BUF];
                year_path(path, s->dir, y);
                remove(path);
                BL_TRACE(BL_LOG_DEBUG, TAG, "%04d.json of console ..%s is older than what is kept: removed", y, SYNC_GROUP_TAIL(s->console));
            } else {
                fold_year(s, w, y, floor, false);
            }
        }
        cover_trim(x, floor);
        // What was answered from an older day is no longer held from that day.
        if (x->floor_done && (!x->floor[0] || strcmp(x->floor, floor) < 0)) copy(x->floor, 11, floor);
        bytes_refresh(s);
        BL_TRACE(BL_LOG_INFO, TAG, "console ..%s: what is older than %s is erased; %u day(s) held, %u B", SYNC_GROUP_TAIL(s->console), floor,
                 (unsigned)sync_ga_index_days(x), (unsigned)x->bytes);
    }
    sync_ga_store_save(s);
    return true;
}

// ---- asking ----

bool sync_ga_store_plan(SyncGaStore *s, SyncGaMode mode, const char *from, bool resumed, bool peer_online, uint64_t now_ms)
{
    if (!sync_ga_store_usable(s)) return false;
    SyncGaIndex *x = &s->index;
    const bool active = x->state == SyncGaAsk_Asking || x->state == SyncGaAsk_Receiving;
    const bool wanted = mode == SyncGaMode_All || (mode == SyncGaMode_From && date_ok(from));
    const char *goal = mode == SyncGaMode_From ? from : "";
    const bool have = x->floor_done && (!x->floor[0] || (goal[0] && strcmp(x->floor, goal) <= 0));
    const bool stalled = active && peer_online && now_ms - s->heard_ms >= SYNC_GA_STALL_MS;
    // "It is back" a moment after the request was made is the same coming back: not asked twice.
    if (active && now_ms - s->heard_ms < SYNC_GA_QUIET_MS) resumed = false;
    if (wanted && !have) {
        const bool same = !x->gap && !strcmp(x->from, goal);
        if (active && same) {
            if (!resumed && !stalled) return false;
            BL_TRACE(BL_LOG_INFO, TAG, "console ..%s's history is asked for again after %s (%s)", SYNC_GROUP_TAIL(s->console), x->through[0] ? x->through : "nothing",
                     resumed ? "it is back" : "its answer stopped");
        } else if (x->state == SyncGaAsk_Refused && same && !resumed) {
            return false;   // asked again when it is back
        } else {
            x->gap = false;
            copy(x->from, 11, goal);
            x->until[0] = x->first[0] = x->through[0] = '\0';
            x->got = x->of = 0;
            BL_TRACE(BL_LOG_INFO, TAG, "console ..%s is asked for its history %s%s", SYNC_GROUP_TAIL(s->console), goal[0] ? "from " : "as far back as it goes",
                     goal);
        }
    } else if (active && !x->gap) {
        // The history is no longer wanted that far back: the request is dropped.
        x->state = SyncGaAsk_Idle;
        s->want_dirty = true;
        BL_TRACE(BL_LOG_INFO, TAG, "console ..%s's history is no longer asked for", SYNC_GROUP_TAIL(s->console));
        sync_ga_store_save(s);
        return true;
    } else if (active && (resumed || stalled)) {
        BL_TRACE(BL_LOG_DEBUG, TAG, "the days console ..%s missed are asked for again after %s", SYNC_GROUP_TAIL(s->console), x->through[0] ? x->through : "nothing");
    } else {
        return false;
    }
    x->seq++;
    x->state = SyncGaAsk_Asking;
    s->heard_ms = now_ms;
    s->want_dirty = true;
    s->open_date[0] = '\0';
    sync_ga_store_save(s);
    return true;
}

size_t sync_ga_store_want(const SyncGaStore *s, char *out, size_t cap)
{
    const SyncGaIndex *x = &s->index;
    if (!sync_ga_store_usable(s) || (x->state != SyncGaAsk_Asking && x->state != SyncGaAsk_Receiving)) return 0;
    SyncGaWant w;
    memset(&w, 0, sizeof(w));
    w.seq = x->seq;
    copy(w.from, 11, x->from);
    copy(w.after, 11, x->through);
    copy(w.until, 11, x->until);
    return sync_ga_want_build(&w, out, cap);
}

// ---- answering ----

static bool send_wants(const SyncGaSend *s, const SyncGaRow *r)
{
    if (r->imported || r->total[0] || !(r->title_id[0] || r->name[0])) return false;
    if (s->after[0] && strcmp(r->date, s->after) <= 0) return false;
    if (s->from[0] && strcmp(r->date, s->from) < 0) return false;
    return !(s->until[0] && strcmp(r->date, s->until) > 0);
}

void sync_ga_send_start(SyncGaSend *s, SyncGaWork *w, const char *archive_dir, const char *console, const SyncGaWant *want)
{
    memset(s, 0, sizeof(*s));
    copy(s->console, sizeof(s->console), console);
    s->seq = want->seq;
    copy(s->from, 11, want->from);
    copy(s->until, 11, want->until);
    copy(s->after, 11, want->after);
    years_in(archive_dir, s->years, NULL);
    s->year = SYNC_GA_YEAR_MIN;
    const char *start = s->after[0] && (!s->from[0] || strcmp(s->after, s->from) > 0) ? s->after : s->from;
    if (start[0] && year_of(start) > s->year) s->year = year_of(start);
    // The days there are to send, for the progress.
    char prev[11] = "";
    for (int y = s->year; y <= SYNC_GA_YEAR_MAX; y++) {
        if (!year_bit(s->years, y)) continue;
        char path[PATH_BUF];
        year_path(path, archive_dir, y);
        FILE *f = open_read(path);
        size_t len;
        for (int rc; f && (rc = read_line(f, w->line, sizeof(w->line), &len)) != 0;) {
            SyncGaRow r;
            if (rc != 1 || !sync_ga_row_parse(w->line, len, &r) || !send_wants(s, &r) || !strcmp(r.date, prev)) continue;
            copy(prev, 11, r.date);
            s->of++;
        }
        if (f) fclose(f);
    }
    s->active = true;
    BL_TRACE(BL_LOG_INFO, TAG, "console ..%s asks for the history %s%s%s%s (request %u): %u day(s) to send", SYNC_GROUP_TAIL(console), s->from[0] ? "from " : "whole",
             s->from, s->after[0] ? ", after " : "", s->after, (unsigned)s->seq, (unsigned)s->of);
}

size_t sync_ga_send_refuse(uint32_t seq, char *out, size_t cap)
{
    const int n = snprintf(out, cap, "{\"schema\":%d,\"seq\":%u,\"done\":true,\"refused\":true}", SYNC_GA_SCHEMA, (unsigned)seq);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

static size_t send_done(SyncGaSend *s, char *out, size_t cap)
{
    BlJson j;
    bl_json_init(&j, out, cap);
    bl_json_obj(&j);
    bl_json_kint(&j, "schema", SYNC_GA_SCHEMA);
    bl_json_kint(&j, "seq", s->seq);
    bl_json_kbool(&j, "done", true);
    bl_json_kint(&j, "n", s->n);
    bl_json_kint(&j, "of", s->of > s->n ? s->of : s->n);
    kdate(&j, "first", s->first);
    kdate(&j, "through", s->n ? s->after : "");
    bl_json_obj_end(&j);
    const size_t n = bl_json_end(&j);
    if (n) s->active = false;
    BL_TRACE(BL_LOG_INFO, TAG, "console ..%s has all it asked for: %u day(s) sent, %u line(s) passed over", SYNC_GROUP_TAIL(s->console), (unsigned)s->n,
             (unsigned)s->skipped);
    return n;
}

size_t sync_ga_send_next(SyncGaSend *s, SyncGaWork *w, const char *archive_dir, const SyncGaAccount *accounts, size_t n_accounts, char *out, size_t cap)
{
    if (!s->active) return 0;
    if (cap > SYNC_GA_MSG_MAX) cap = SYNC_GA_MSG_MAX;
    for (;;) {
        while (s->year <= SYNC_GA_YEAR_MAX && !year_bit(s->years, s->year)) s->year++, s->pos = s->size = 0;
        if (s->year > SYNC_GA_YEAR_MAX) {
            if (!s->open[0]) return send_done(s, out, cap);
            // The day in pages ended with the files: its last page is empty.
            const int n = snprintf(out, cap, "{\"schema\":%d,\"seq\":%u,\"date\":\"%s\",\"page\":%d,\"n\":%u,\"of\":%u,\"rows\":[],\"last\":true}", SYNC_GA_SCHEMA,
                                   (unsigned)s->seq, s->open, s->page, (unsigned)(s->n + 1), (unsigned)s->of);
            copy(s->after, 11, s->open);
            if (!s->first[0]) copy(s->first, 11, s->open);
            s->n++;
            s->open[0] = '\0';
            return n > 0 && (size_t)n < cap ? (size_t)n : 0;
        }
        char path[PATH_BUF];
        year_path(path, archive_dir, s->year);
        FILE *f = open_read(path);
        if (!f) {
            // PlayGuard is writing it again, or it is gone.
            if (++s->retries < 5) return 0;
            BL_TRACE(BL_LOG_WARN, TAG, "%04d.json of this console's history cannot be opened: that year is not sent", s->year);
            s->retries = 0;
            s->year++, s->pos = s->size = 0;
            continue;
        }
        s->retries = 0;
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        // PlayGuard wrote the file again meanwhile: read from its start, past what was sent.
        const bool again = s->size && size != s->size;
        if (again) {
            BL_TRACE(BL_LOG_DEBUG, TAG, "%04d.json of this console's history changed while it was sent: read again past %s", s->year, s->after[0] ? s->after : "nothing");
            s->pos = 0;
        }
        s->size = size;
        fseek(f, s->pos, SEEK_SET);
        char cur[11] = "";
        size_t at = 0, len;
        uint32_t rows = 0, passed = 0;
        bool complete = false, end = false;
        long next = s->pos;
        for (;;) {
            const long here = ftell(f);
            const int rc = read_line(f, w->line, sizeof(w->line), &len);
            if (rc == 0) {
                end = true;
                break;
            }
            SyncGaRow r;
            if (rc != 1 || !sync_ga_row_parse(w->line, len, &r)) {
                s->skipped += rc == 2 || (rc == 1 && strchr(w->line, '{') && strstr(w->line, "\"date\""));
                continue;
            }
            if (!send_wants(s, &r)) continue;
            if (again && s->open[0] && !strcmp(r.date, s->open) && passed < s->open_rows) {
                passed++;
                continue;
            }
            if (!cur[0]) {
                if (s->open[0] && strcmp(r.date, s->open)) {   // the day in pages was over
                    copy(cur, 11, s->open);
                    complete = true;
                    next = here;
                    break;
                }
                copy(cur, 11, r.date);
            } else if (strcmp(r.date, cur)) {
                complete = true;
                next = here;
                break;
            }
            if (!at) {
                const int h = snprintf(out, cap, "{\"schema\":%d,\"seq\":%u,\"date\":\"%s\",\"page\":%d,\"n\":%u,\"of\":%u,\"rows\":[", SYNC_GA_SCHEMA, (unsigned)s->seq, cur,
                                       s->open[0] ? s->page : 0, (unsigned)(s->n + 1), (unsigned)(s->of > s->n ? s->of : s->n + 1));
                if (h <= 0 || (size_t)h + 32 >= cap) {
                    fclose(f);
                    return 0;
                }
                at = (size_t)h;
            }
            if (!r.uid[0] && r.account[0]) {
                const SyncGaAccount *found = NULL;
                unsigned same = 0;
                for (size_t i = 0; i < n_accounts; i++)
                    if (accounts[i].nickname && !strcmp(accounts[i].nickname, r.account)) found = &accounts[i], same++;
                if (same == 1) memcpy(r.uid, found->uid, 33);
            }
            const size_t rl = sync_ga_row_write(&r, false, w->out, sizeof(w->out));
            if (!rl) {
                s->skipped++;
                continue;
            }
            if (at + rl + 1 + 16 >= cap) {
                if (!rows) {   // a row larger than a message: cannot be
                    s->skipped++;
                    continue;
                }
                next = here;   // the page is full: this row opens the next one
                break;
            }
            if (rows) out[at++] = ',';
            memcpy(out + at, w->out, rl);
            at += rl;
            rows++;
        }
        fclose(f);
        if (!cur[0]) {   // nothing more in this year
            s->year++, s->pos = s->size = 0;
            continue;
        }
        if (!at) {
            const int h = snprintf(out, cap, "{\"schema\":%d,\"seq\":%u,\"date\":\"%s\",\"page\":%d,\"n\":%u,\"of\":%u,\"rows\":[", SYNC_GA_SCHEMA, (unsigned)s->seq, cur, s->page,
                                   (unsigned)(s->n + 1), (unsigned)(s->of > s->n ? s->of : s->n + 1));
            if (h <= 0 || (size_t)h + 32 >= cap) return 0;
            at = (size_t)h;
        }
        if (end) complete = true;   // a day is of one year
        at += (size_t)snprintf(out + at, cap - at, "],\"last\":%s}", complete ? "true" : "false");
        if (end) {
            s->year++, s->pos = s->size = 0;
        } else {
            s->pos = next;
        }
        BL_TRACE(BL_LOG_VERBOSE, TAG, "day %s for console ..%s: %u row(s), page %d%s, %u B (%u of %u)", cur, SYNC_GROUP_TAIL(s->console), (unsigned)rows,
                 s->open[0] ? s->page : 0, complete ? ", whole" : "", (unsigned)at, (unsigned)(s->n + 1), (unsigned)s->of);
        if (complete) {
            copy(s->after, 11, cur);
            if (!s->first[0]) copy(s->first, 11, cur);
            s->n++;
            s->open[0] = '\0';
            s->page = 0;
            s->open_rows = 0;
        } else {
            copy(s->open, 11, cur);
            s->page = (s->open_rows ? s->page : 0) + 1;
            s->open_rows += rows;
        }
        return at;
    }
}
