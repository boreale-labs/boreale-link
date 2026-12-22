// probe_menu — see probe_menu.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_menu.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bl_kv.h"

#define ACTS_LED \
    "Lights the HOME button of each paired controller for a few seconds. It stops by itself and an off pattern is sent at the end."
#define ACTS_HOME \
    "Asks the system to ignore the HOME button for three 10 s windows, then gives it back. Not run on a console yet: if the program is killed inside a window, the block may last until a restart."
#define ACTS_LINK \
    "Takes this console off its Wi-Fi for a few minutes: no internet, no FTP, no Home Assistant. Two consoles needed, one on T22 and one on T23. "\
    "It moves 256 MiB each way, twice, keeps nothing, then closes the link and checks that the Wi-Fi is back. Do not press HOME meanwhile."

const ProbeTestInfo PROBE_TESTS[] = {
    {"T0",  "Context: firmware, model, SD folders, how it was started",       NULL, 0,  true,  true,  false, false},
    {"T1",  "Services a session opens on, and the verdict GO / NO-GO",        NULL, 2,  false, true,  false, false},
    {"T2",  "Parental controls: the read commands, raw",                      NULL, 1,  false, true,  false, false},
    {"T4",  "Play timer: limit, remaining time, state",                       NULL, 1,  false, true,  false, false},
    {"T3",  "Play log: the newest entries",                                   NULL, 1,  false, true,  false, false},
    {"T14", "Installed applications: id, name, flags",                        NULL, 2,  false, true,  false, false},
    {"T12", "Cores, priorities, memory, largest block",                       NULL, 1,  false, true,  false, false},
    {"T17", "Which game runs, by every source an NRO can ask",                NULL, 1,  false, true,  false, false},
    {"T18", "Eight harmless supervisor calls",                                 NULL, 1,  false, true,  false, false},
    {"T19", "/kaihen/plugin-status.txt and the plugins HEN lists",            NULL, 1,  false, true,  false, false},
    {"T20", "HOME-button LED of the paired controllers (you watch it)",       ACTS_LED,  14, false, false, true, false},
    {"T21", "HOME-button block: three windows, you press HOME in each",       ACTS_HOME, 32, false, false, true, false},
    {"T22", "Direct link, this console OPENS it (T23 on the other one)",      ACTS_LINK, 240, false, false, true, true},
    {"T23", "Direct link, this console JOINS it (T22 on the other one)",      ACTS_LINK, 240, false, false, true, true},
    {"T13", "Applet type, focus and mode for 45 s (HOME, sleep, dock)",       NULL, 45, false, false, true, false},
};
const size_t PROBE_TEST_COUNT = sizeof(PROBE_TESTS) / sizeof(PROBE_TESTS[0]);

size_t probe_test_index(const char *id)
{
    if (!id) return PROBE_TEST_COUNT;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)
        if (!strcmp(PROBE_TESTS[i].id, id)) return i;
    return PROBE_TEST_COUNT;
}

bool probe_test_acts(size_t index)
{
    return index < PROBE_TEST_COUNT && PROBE_TESTS[index].warning != NULL;
}

// ---- the selection ----

ProbeMask probe_mask_defaults(void)
{
    ProbeMask m = 0;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)
        if ((PROBE_TESTS[i].locked || PROBE_TESTS[i].default_on) && !probe_test_acts(i)) m |= (ProbeMask)1u << i;
    return m;
}

ProbeMask probe_mask_reads(void)
{
    ProbeMask m = 0;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)
        if (!probe_test_acts(i)) m |= (ProbeMask)1u << i;
    return m;
}

bool probe_mask_has(ProbeMask mask, size_t index)
{
    return index < PROBE_TEST_COUNT && (mask >> index & 1u);
}

ProbeMask probe_mask_toggle(ProbeMask mask, size_t index)
{
    if (index >= PROBE_TEST_COUNT || PROBE_TESTS[index].locked) return mask;
    return mask ^ ((ProbeMask)1u << index);
}

ProbeMask probe_mask_unasked(ProbeMask mask)
{
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)
        if (PROBE_TESTS[i].ask_each) mask &= ~((ProbeMask)1u << i);
    return mask;
}

ProbeMask probe_mask_confirmed(ProbeMask mask, size_t index)
{
    if (index >= PROBE_TEST_COUNT) return mask;
    if (PROBE_TESTS[index].ask_each) mask = probe_mask_unasked(mask);
    return mask | (ProbeMask)1u << index;
}

unsigned probe_mask_count(ProbeMask mask)
{
    unsigned n = 0;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) n += probe_mask_has(mask, i) ? 1u : 0u;
    return n;
}

unsigned probe_mask_seconds(ProbeMask mask)
{
    unsigned s = 0;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)
        if (probe_mask_has(mask, i)) s += PROBE_TESTS[i].seconds;
    return s;
}

// ---- the saved selection ----

void probe_conf_defaults(ProbeConf *conf)
{
    memset(conf, 0, sizeof(*conf));
    conf->mask      = probe_mask_defaults();
    conf->ui        = ProbeUi_Auto;
    conf->may_write = true;
    conf->schema    = PROBE_CONF_SCHEMA;
}

typedef struct {
    ProbeConf *conf;
    BlKvFile  *file;
} ConfCtx;

static ProbeMask parse_tests(const char *value, bool acts)
{
    ProbeMask m = 0;   // the locked trials are added back below
    char id[8];
    size_t n = 0;
    for (const char *p = value;; p++) {
        if (*p == ',' || *p == '\0' || *p == ' ') {
            if (n) {
                id[n] = '\0';
                const size_t i = probe_test_index(id);
                if (i < PROBE_TEST_COUNT && probe_test_acts(i) == acts && !PROBE_TESTS[i].ask_each) m |= (ProbeMask)1u << i;   // tests=: never one that acts; acts=: only those, but for T22 and T23
                n = 0;
            }
            if (*p == '\0') break;
        } else if (n + 1 < sizeof(id)) {
            id[n++] = *p;
        } else {
            n = 0;   // too long to be an id: dropped with the rest of its word
        }
    }
    for (size_t i = 0; i < PROBE_TEST_COUNT && !acts; i++)
        if (PROBE_TESTS[i].locked) m |= (ProbeMask)1u << i;
    return m;
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    ConfCtx *c = (ConfCtx *)ctx;
    if (!strcmp(key, "tests")) {
        c->conf->mask = parse_tests(value, false);
    } else if (!strcmp(key, "acts")) {
        c->conf->acts = parse_tests(value, true);
    } else if (!strcmp(key, "ui")) {
        if (!strcmp(value, "on")) c->conf->ui = ProbeUi_On;
        else if (!strcmp(value, "off")) c->conf->ui = ProbeUi_Off;
        else c->conf->ui = ProbeUi_Auto;
    } else {
        bl_kv_keep(c->file, key, value);
    }
}

void probe_conf_parse(ProbeConf *conf, const char *text, size_t len)
{
    probe_conf_defaults(conf);
    if (!text || !len) return;
    BlKvFile file;
    bl_kv_file_init(&file, conf->kept, sizeof(conf->kept));
    ConfCtx ctx = {conf, &file};
    bl_kv_read(&file, text, len, on_kv, &ctx);
    conf->found         = true;
    conf->schema        = file.schema;
    conf->skipped       = file.skipped;
    conf->kept_len      = file.len;
    conf->kept_overflow = file.overflow;
    conf->may_write     = bl_kv_may_rewrite(&file, PROBE_CONF_SCHEMA);
    if (file.schema > PROBE_CONF_SCHEMA || file.schema == 0) {
        // A newer file is read for nothing: the defaults, and it is left as it is.
        probe_conf_defaults(conf);
        conf->found     = true;
        conf->schema    = file.schema;
        conf->may_write = false;
    }
}

size_t probe_conf_write(const ProbeConf *conf, ProbeMask mask, char *out, size_t cap)
{
    if (!conf || !out || !cap) return 0;
    int n = snprintf(out, cap, "# Boreale probe: what the screen runs (probe/README.md).\nschema=%u\ntests=", (unsigned)PROBE_CONF_SCHEMA);
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t len = (size_t)n;
    bool first = true;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        if (!probe_mask_has(mask, i) || probe_test_acts(i) || PROBE_TESTS[i].locked) continue;
        n = snprintf(out + len, cap - len, "%s%s", first ? "" : ",", PROBE_TESTS[i].id);
        if (n < 0 || (size_t)n >= cap - len) return 0;
        len += (size_t)n;
        first = false;
    }
    if (conf->acts) {
        n = snprintf(out + len, cap - len, "\nacts=");
        if (n < 0 || (size_t)n >= cap - len) return 0;
        len += (size_t)n;
        first = true;
        for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
            if (!probe_mask_has(conf->acts, i)) continue;
            n = snprintf(out + len, cap - len, "%s%s", first ? "" : ",", PROBE_TESTS[i].id);
            if (n < 0 || (size_t)n >= cap - len) return 0;
            len += (size_t)n;
            first = false;
        }
    }
    const char *ui = conf->ui == ProbeUi_On ? "on" : conf->ui == ProbeUi_Off ? "off" : "auto";
    n = snprintf(out + len, cap - len, "\nui=%s\n", ui);
    if (n < 0 || (size_t)n >= cap - len) return 0;
    len += (size_t)n;
    BlKvFile kept;
    memset(&kept, 0, sizeof(kept));
    kept.kept = (char *)conf->kept;
    kept.cap  = sizeof(conf->kept);
    kept.len  = conf->kept_len;
    return bl_kv_write_kept(&kept, out, cap, len);
}

bool probe_ui_wanted(ProbeUiMode mode, const char *state_text, bool screen_proven)
{
    if (mode == ProbeUi_On) return true;
    if (mode == ProbeUi_Off) return false;
    if (screen_proven) return true;
    // Not proven: only a state that says the last start got as far as a frame.
    return state_text == NULL || strncmp(state_text, "begin", 5) != 0;
}

// ---- a run that did not come back ----

void probe_state_init(ProbeRunState *st)
{
    memset(st, 0, sizeof(*st));
    st->current   = PROBE_TEST_COUNT;
    st->may_write = true;
}

static void put_ids(char *out, size_t cap, size_t *len, ProbeMask mask)
{
    bool first = true;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        if (!probe_mask_has(mask, i)) continue;
        const int n = snprintf(out + *len, cap - *len, "%s%s", first ? "" : ",", PROBE_TESTS[i].id);
        if (n < 0 || (size_t)n >= cap - *len) return;
        *len += (size_t)n;
        first = false;
    }
}

size_t probe_state_format(const ProbeRunState *st, char *out, size_t cap)
{
    if (!st || !out || cap < 16) return 0;
    size_t len = 0;
    int n = snprintf(out, cap, "schema=%u\nactive=%d\nselected=", (unsigned)PROBE_RUN_SCHEMA, st->active ? 1 : 0);
    if (n < 0 || (size_t)n >= cap) return 0;
    len = (size_t)n;
    put_ids(out, cap, &len, st->selected);
    n = snprintf(out + len, cap - len, "\ndone=");
    if (n < 0 || (size_t)n >= cap - len) return 0;
    len += (size_t)n;
    put_ids(out, cap, &len, st->done);
    n = snprintf(out + len, cap - len, "\ncurrent=%s\nstep=%s\ncrashed=", st->current < PROBE_TEST_COUNT ? PROBE_TESTS[st->current].id : "", st->step);
    if (n < 0 || (size_t)n >= cap - len) return 0;
    len += (size_t)n;
    put_ids(out, cap, &len, st->crashed);
    n = snprintf(out + len, cap - len, "\ncrashed_steps=%s\n", st->crashed_steps);
    if (n < 0 || (size_t)n >= cap - len) return 0;
    return len + (size_t)n;
}

// Every id in a list, whatever the trial is: the run state records what happened.
static ProbeMask parse_ids(const char *value)
{
    ProbeMask m = 0;
    char id[8];
    size_t n = 0;
    for (const char *p = value;; p++) {
        if (*p == ',' || *p == '\0' || *p == ' ') {
            if (n) {
                id[n] = '\0';
                const size_t i = probe_test_index(id);
                if (i < PROBE_TEST_COUNT) m |= (ProbeMask)1u << i;
                n = 0;
            }
            if (*p == '\0') break;
        } else if (n + 1 < sizeof(id)) {
            id[n++] = *p;
        } else {
            n = 0;
        }
    }
    return m;
}

static void on_state_kv(void *ctx, const char *key, const char *value)
{
    ProbeRunState *st = (ProbeRunState *)ctx;
    if (!strcmp(key, "active")) st->active = value[0] == '1';
    else if (!strcmp(key, "selected")) st->selected = parse_ids(value);
    else if (!strcmp(key, "done")) st->done = parse_ids(value);
    else if (!strcmp(key, "crashed")) st->crashed = parse_ids(value);
    else if (!strcmp(key, "current")) st->current = probe_test_index(value);
    else if (!strcmp(key, "step")) snprintf(st->step, sizeof(st->step), "%s", value);
    else if (!strcmp(key, "crashed_steps")) snprintf(st->crashed_steps, sizeof(st->crashed_steps), "%s", value);
}

void probe_state_parse(ProbeRunState *st, const char *text, size_t len)
{
    probe_state_init(st);
    if (!text || !len) return;
    BlKvFile file;
    char kept[8];
    bl_kv_file_init(&file, kept, sizeof(kept));
    bl_kv_read(&file, text, len, on_state_kv, st);
    if (file.schema != PROBE_RUN_SCHEMA) {
        // A newer (or unreadable) file is not ours to read or to write over.
        probe_state_init(st);
        st->may_write = false;
    }
}

size_t probe_state_recover(ProbeRunState *st, char *step_out)
{
    size_t fell = PROBE_TEST_COUNT;
    if (step_out) step_out[0] = '\0';
    if (st->active && st->current < PROBE_TEST_COUNT) {
        fell = st->current;
        if (st->step[0]) {
            const size_t have = strlen(st->crashed_steps);
            const int n = snprintf(st->crashed_steps + have, sizeof(st->crashed_steps) - have, "%s%s:%s", have ? "," : "",
                                   PROBE_TESTS[fell].id, st->step);
            if (n < 0 || (size_t)n >= sizeof(st->crashed_steps) - have) st->crashed_steps[have] = '\0';   // full: not recorded
            if (step_out) snprintf(step_out, PROBE_STEP_MAX, "%s", st->step);
        } else {
            st->crashed |= (ProbeMask)1u << fell;
        }
    }
    st->active  = false;
    st->current = PROBE_TEST_COUNT;
    st->step[0] = '\0';
    return fell;
}

bool probe_state_step_crashed(const ProbeRunState *st, const char *test_id, const char *step)
{
    char key[PROBE_STEP_MAX + 8];
    snprintf(key, sizeof(key), "%s:%s", test_id, step);
    const size_t kl = strlen(key);
    for (const char *p = st->crashed_steps; *p;) {
        const char *end = strchr(p, ',');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n == kl && !strncmp(p, key, kl)) return true;
        if (!end) break;
        p = end + 1;
    }
    return false;
}

ProbeMask probe_state_resume(const ProbeRunState *st)
{
    return st->selected & ~st->done & ~st->crashed;
}

void probe_state_forgive(ProbeRunState *st, ProbeMask ticked)
{
    st->crashed &= ~ticked;
}

// ---- a run ----

void probe_run_init(ProbeRun *run, ProbeMask mask)
{
    memset(run, 0, sizeof(*run));
    run->mask    = mask;
    run->current = PROBE_TEST_COUNT;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) run->status[i] = probe_mask_has(mask, i) ? ProbeRun_Pending : ProbeRun_Off;
}

void probe_run_begin(ProbeRun *run, size_t index, const ProbeLog *log)
{
    if (index >= PROBE_TEST_COUNT) return;
    run->current        = index;
    run->status[index]  = ProbeRun_Running;
    run->base_errors    = log ? log->by_level[ProbeLevel_Error] : 0;
    run->base_warnings  = log ? log->by_level[ProbeLevel_Warning] : 0;
}

void probe_run_end(ProbeRun *run, size_t index, const ProbeLog *log, bool skipped, uint32_t elapsed_ms)
{
    if (index >= PROBE_TEST_COUNT) return;
    const unsigned e = log ? log->by_level[ProbeLevel_Error] - run->base_errors : 0;
    const unsigned w = log ? log->by_level[ProbeLevel_Warning] - run->base_warnings : 0;
    run->errors[index]   = e;
    run->warnings[index] = w;
    run->ms[index]       = elapsed_ms;
    run->total_ms       += elapsed_ms;
    run->status[index]   = skipped ? ProbeRun_Skipped : e ? ProbeRun_Fail : w ? ProbeRun_Warn : ProbeRun_Ok;
    run->current         = PROBE_TEST_COUNT;
}

void probe_run_result(ProbeRun *run, size_t index, const char *fmt, ...)
{
    if (index >= PROBE_TEST_COUNT) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(run->result[index], PROBE_RESULT_MAX, fmt, ap);
    va_end(ap);
}

void probe_run_tail(ProbeRun *run, const char *line, size_t len)
{
    // "[   1234 ms] I text": the time and the level go to their own columns.
    uint32_t ms    = 0;
    char     level = 'I';
    if (len > 0 && line[0] == '[') {
        const char *close = memchr(line, ']', len);
        if (close) {
            for (const char *p = line + 1; p < close; p++)
                if (*p >= '0' && *p <= '9') ms = ms * 10u + (uint32_t)(*p - '0');
            len -= (size_t)(close + 1 - line);
            line = close + 1;
            while (len && *line == ' ') {
                line++;
                len--;
            }
        }
    }
    if (len >= 2 && line[1] == ' ' && (line[0] == 'E' || line[0] == 'W' || line[0] == 'I' || line[0] == 'D' || line[0] == 'V')) {
        level = line[0];
        line += 2;
        len -= 2;
    }
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    const unsigned at = run->tail_total % PROBE_TAIL_LINES;
    if (len > PROBE_TAIL_WIDTH) len = PROBE_TAIL_WIDTH;
    memcpy(run->tail[at], line, len);
    run->tail[at][len]  = '\0';
    run->tail_level[at] = level;
    run->tail_ms[at]    = ms;
    run->tail_total++;
}

const char *probe_run_status_name(ProbeRunStatus status)
{
    switch (status) {
    case ProbeRun_Pending: return "wait";
    case ProbeRun_Running: return "...";
    case ProbeRun_Ok:      return "ok";
    case ProbeRun_Warn:    return "WARN";
    case ProbeRun_Fail:    return "FAIL";
    case ProbeRun_Skipped: return "skip";
    default:               return "";
    }
}

ProbeRunStatus probe_run_worst(const ProbeRun *run)
{
    ProbeRunStatus worst = ProbeRun_Ok;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        const ProbeRunStatus s = run->status[i];
        if (s == ProbeRun_Fail) return ProbeRun_Fail;
        if (s == ProbeRun_Warn) worst = ProbeRun_Warn;
    }
    return worst;
}

// ---- the report ----

typedef struct {
    char  *out;
    size_t cap, len;
} Out;

static void put(Out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(Out *o, const char *fmt, ...)
{
    if (o->len + 1 >= o->cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(o->out + o->len, o->cap - o->len, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    o->len += (size_t)n < o->cap - o->len ? (size_t)n : o->cap - o->len - 1;
}

size_t probe_report(char *out, size_t cap, const char *flavor, const char *version, const char *context, const char *services, const ProbeRun *run, unsigned log_lines)
{
    Out o = {out, cap, 0};
    if (!out || !cap) return 0;
    out[0] = '\0';
    put(&o, "Boreale console probe %s (%s): summary\n", version ? version : "?", flavor ? flavor : "?");
    put(&o, "Detail: the log next to this file (%u lines). Paste both in workbench#1048.\n", log_lines);
    if (context && context[0]) put(&o, "%s%s", context, context[strlen(context) - 1] == '\n' ? "" : "\n");
    put(&o, "\n");
    put(&o, "%-4s %-5s %-5s %-6s %s\n", "id", "state", "E/W", "ms", "verdict / what it asks");
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        if (run->status[i] == ProbeRun_Off) {
            put(&o, "%-4s %-5s\n", PROBE_TESTS[i].id, "off");
            continue;
        }
        char ew[16];
        snprintf(ew, sizeof(ew), "%u/%u", run->errors[i], run->warnings[i]);
        put(&o, "%-4s %-5s %-5s %-6u %s%s%s\n", PROBE_TESTS[i].id, probe_run_status_name(run->status[i]), ew, (unsigned)run->ms[i],
               run->result[i], run->result[i][0] ? "  -  " : "", PROBE_TESTS[i].title);
    }
    if (services && services[0]) put(&o, "\nServices T1 tried (what each is for in our programs):\n%s", services);
    put(&o, "\nOverall: %s in %u ms\n", probe_run_status_name(probe_run_worst(run)), (unsigned)run->total_ms);
    return o.len;
}

// ---- the reports kept ----

void probe_report_stamp(long long t, char *out, size_t cap)
{
    if (!out || !cap) return;
    if (t < 1672531200LL) {   // 2023-01-01: the console's clock was never set
        snprintf(out, cap, "nodate");
        return;
    }
    long long days = t / 86400, rem = t % 86400;
    // Civil from days (H. Hinnant): days since 1970-01-01 to y-m-d.
    days += 719468;
    const long long era = days / 146097, doe = days % 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const long long d = doy - (153 * mp + 2) / 5 + 1;
    const long long m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    snprintf(out, cap, "%04lld%02lld%02lld-%02lld%02lld%02lld", y, m, d, rem / 3600, rem % 3600 / 60, rem % 60);
}

bool probe_report_is_stamped(const char *name, const char *flavor)
{
    char head[40];
    snprintf(head, sizeof(head), "probe-%s-", flavor);
    const size_t hl = strlen(head), nl = strlen(name), tl = strlen(".report.txt");
    if (nl <= hl + tl || strncmp(name, head, hl) != 0) return false;
    if (strcmp(name + nl - tl, ".report.txt") != 0) return false;
    return nl - hl - tl <= 15;   // the stamp: 15 characters, or "nodate"
}

size_t probe_report_stale(const char (*names)[PROBE_REPORT_NAME_MAX], size_t count, const char *flavor, size_t keep, size_t *stale_out)
{
    size_t idx[64], n = 0;
    for (size_t i = 0; i < count && n < 64; i++)
        if (probe_report_is_stamped(names[i], flavor)) idx[n++] = i;
    if (n <= keep) return 0;
    // Oldest first: by name, which is by stamp; "nodate" sorts after the digits, so it is moved ahead.
    for (size_t a = 1; a < n; a++) {
        const size_t v = idx[a];
        size_t b = a;
        while (b > 0) {
            const bool vn = strstr(names[v], "-nodate.") != NULL, pn = strstr(names[idx[b - 1]], "-nodate.") != NULL;
            const bool before = vn != pn ? vn : strcmp(names[v], names[idx[b - 1]]) < 0;
            if (!before) break;
            idx[b] = idx[b - 1];
            b--;
        }
        idx[b] = v;
    }
    const size_t stale = n - keep;
    for (size_t i = 0; i < stale; i++) stale_out[i] = idx[i];
    return stale;
}
