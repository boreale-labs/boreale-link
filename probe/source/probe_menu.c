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

const ProbeTestInfo PROBE_TESTS[] = {
    {"T0",  "Context: firmware, model, SD folders, how it was started",       NULL, 0,  true,  true,  false},
    {"T1",  "Services a session opens on, and the verdict GO / NO-GO",        NULL, 2,  false, true,  false},
    {"T2",  "Parental controls: the read commands, raw",                      NULL, 1,  false, true,  false},
    {"T4",  "Play timer: limit, remaining time, state",                       NULL, 1,  false, true,  false},
    {"T3",  "Play log: the newest entries",                                   NULL, 1,  false, true,  false},
    {"T14", "Installed applications: id, name, flags",                        NULL, 2,  false, true,  false},
    {"T12", "Cores, priorities, memory, largest block",                       NULL, 1,  false, true,  false},
    {"T17", "Which game runs, by every source an NRO can ask",                NULL, 1,  false, true,  false},
    {"T18", "Nine harmless supervisor calls",                                 NULL, 1,  false, true,  false},
    {"T19", "/kaihen/plugin-status.txt and the plugins HEN lists",            NULL, 1,  false, true,  false},
    {"T20", "HOME-button LED of the paired controllers (you watch it)",       ACTS_LED,  14, false, false, true},
    {"T21", "HOME-button block: three windows, you press HOME in each",       ACTS_HOME, 32, false, false, true},
    {"T13", "Applet type, focus and mode for 45 s (HOME, sleep, dock)",       NULL, 45, false, false, true},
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
                if (i < PROBE_TEST_COUNT && probe_test_acts(i) == acts) m |= (ProbeMask)1u << i;   // tests=: never one that acts; acts=: only those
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
    // Drop the "[ 1234 ms] " prefix: the screen has its own columns.
    if (len > 0 && line[0] == '[') {
        const char *close = memchr(line, ']', len);
        if (close) {
            len -= (size_t)(close + 1 - line);
            line = close + 1;
            while (len && *line == ' ') {
                line++;
                len--;
            }
        }
    }
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) len--;
    char *slot = run->tail[run->tail_total % PROBE_TAIL_LINES];
    if (len > PROBE_TAIL_WIDTH) len = PROBE_TAIL_WIDTH;
    memcpy(slot, line, len);
    slot[len] = '\0';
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

// ---- the frames ----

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

// `text` wrapped at the console's width, each line indented.
static void put_wrapped(Out *o, const char *indent, const char *text)
{
    const size_t width = 78 - strlen(indent);
    const char *p = text;
    while (*p) {
        while (*p == ' ') p++;
        size_t n = strlen(p);
        if (n > width) {
            n = width;
            while (n > 0 && p[n] != ' ') n--;
            if (n == 0) n = width;   // a word longer than the line: cut it
        }
        put(o, "%s%.*s\n", indent, (int)n, p);
        p += n;
    }
}

size_t probe_ui_menu(char *out, size_t cap, const char *flavor, const char *version, ProbeMask mask, size_t cursor, const char *notice)
{
    Out o = {out, cap, 0};
    if (!out || !cap) return 0;
    out[0] = '\0';
    put(&o, "Boreale console probe %s (%s)\n", version ? version : "?", flavor ? flavor : "?");
    put(&o, "Pick what to run, then press +. Nothing is installed or changed by a read.\n\n");
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        const ProbeTestInfo *t = &PROBE_TESTS[i];
        const bool on = probe_mask_has(mask, i);
        put(&o, "%c [%c] %-3s %-60.60s", i == cursor ? '>' : ' ', t->locked ? '*' : on ? 'x' : ' ', t->id, t->title);
        if (t->warning) put(&o, " !");
        else if (t->person) put(&o, " *");
        put(&o, "\n");
    }
    put(&o, "\n  ! acts on the console for a moment: asks first, never saved\n");
    put(&o, "  * waits for you at the console       Selected: %u trials, about %u s\n", probe_mask_count(mask), probe_mask_seconds(mask));
    if (cursor < PROBE_TEST_COUNT && PROBE_TESTS[cursor].warning) {
        put(&o, "\n");
        put_wrapped(&o, "  ", PROBE_TESTS[cursor].warning);
    }
    if (notice && *notice) {
        put(&o, "\n");
        put_wrapped(&o, "  ", notice);
    }
    put(&o, "\n  Up/Down move   A tick   X defaults   Y every read   + run   B/- exit\n");
    return o.len;
}

size_t probe_ui_confirm(char *out, size_t cap, size_t index)
{
    Out o = {out, cap, 0};
    if (!out || !cap) return 0;
    out[0] = '\0';
    if (!probe_test_acts(index)) return 0;
    put(&o, "%s: %s\n\n", PROBE_TESTS[index].id, PROBE_TESTS[index].title);
    put(&o, "This one is not a read.\n\n");
    put_wrapped(&o, "  ", PROBE_TESTS[index].warning);
    put(&o, "\nIt undoes itself in the function that does it, and it has not been run on every\n");
    put(&o, "firmware. If you worry about this console, leave it unticked.\n\n");
    put(&o, "  A  tick it for this run        B  leave it unticked\n");
    return o.len;
}

size_t probe_ui_run(char *out, size_t cap, const char *flavor, const ProbeRun *run, bool finished, const char *report_path)
{
    Out o = {out, cap, 0};
    if (!out || !cap) return 0;
    out[0] = '\0';
    put(&o, "Boreale console probe (%s): %s\n\n", flavor ? flavor : "?", finished ? "finished" : "running");
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        if (run->status[i] == ProbeRun_Off) continue;
        put(&o, "  %-3s %-4s %-38.38s %-30.30s", PROBE_TESTS[i].id, probe_run_status_name(run->status[i]), PROBE_TESTS[i].title, run->result[i]);
        if (run->errors[i] || run->warnings[i]) put(&o, " E%u W%u", run->errors[i], run->warnings[i]);
        put(&o, "\n");
    }
    put(&o, "\n");
    const unsigned shown = run->tail_total < PROBE_TAIL_LINES ? run->tail_total : PROBE_TAIL_LINES;
    for (unsigned k = 0; k < shown; k++) put(&o, "  %s\n", run->tail[(run->tail_total - shown + k) % PROBE_TAIL_LINES]);
    if (finished) {
        put(&o, "\n  Result: %s (warn = a refusal, which is an answer; FAIL = an error line)\n", probe_run_status_name(probe_run_worst(run)));
        if (report_path && *report_path) put(&o, "  Report and log: %s\n", report_path);
        put(&o, "\n  A back to the list   + quit\n");
    } else {
        put(&o, "\n  B skips the trial that is waiting for you\n");
    }
    return o.len;
}

size_t probe_report(char *out, size_t cap, const char *flavor, const char *version, const ProbeRun *run, unsigned log_lines)
{
    Out o = {out, cap, 0};
    if (!out || !cap) return 0;
    out[0] = '\0';
    put(&o, "Boreale console probe %s (%s): summary\n", version ? version : "?", flavor ? flavor : "?");
    put(&o, "Detail: the log next to this file (%u lines). Paste both in workbench#1048.\n\n", log_lines);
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
    put(&o, "\nOverall: %s in %u ms\n", probe_run_status_name(probe_run_worst(run)), (unsigned)run->total_ms);
    return o.len;
}
