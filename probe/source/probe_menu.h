// probe_menu — the pure half of the probe's screen (probe/): the list of
// trials with what each one does to the console, the selection and the file
// that keeps it, the state of a run, the frames the screen shows and the short
// report written beside the log. No libnx: the host tests render the frames
// into buffers; probe_main.c only draws them and reads the pad.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "probe_text.h"

#ifdef __cplusplus
extern "C" {
#endif

// ---- the trials ----

#define PROBE_TEST_MAX 16

typedef struct {
    const char *id;         // "T1"
    const char *title;      // one line, what it asks the console
    const char *warning;    // NULL for a read; for a trial that acts, what it does and how it is undone
    uint8_t     seconds;    // about how long it takes (0 = instant)
    bool        locked;     // always runs (the log's first lines)
    bool        default_on; // ticked when no selection was saved
    bool        person;     // waits for someone at the console to press something
} ProbeTestInfo;

// In the order the probe runs them: cheap and inert first, the ones that act
// (T20, T21) and the long watch last. A trial that acts has a `warning`; it is
// never ticked by default and never restored from the selection file.
extern const ProbeTestInfo PROBE_TESTS[];
extern const size_t        PROBE_TEST_COUNT;

// Index of a trial by its id ("T21"), or PROBE_TEST_COUNT when unknown.
size_t probe_test_index(const char *id);
bool   probe_test_acts(size_t index);

typedef uint32_t ProbeMask;   // bit i = PROBE_TESTS[i]

ProbeMask probe_mask_defaults(void);                 // locked + default_on
ProbeMask probe_mask_reads(void);                    // every trial that does not act
ProbeMask probe_mask_toggle(ProbeMask mask, size_t index);   // a locked trial stays on
bool      probe_mask_has(ProbeMask mask, size_t index);
unsigned  probe_mask_count(ProbeMask mask);
unsigned  probe_mask_seconds(ProbeMask mask);        // the sum of `seconds`

// ---- the saved selection: /config/boreale/probe/probe.conf (schema 1) ----
//
//     schema=1
//     tests=T1,T2,T3     the reads to run; the ones that act are never read back
//     acts=T20           trials that act, for a run with no screen only: writing it is the consent
//     ui=auto            auto (screen unless the last start froze), on, off
//
// Absent, unreadable or of a newer schema: the defaults, and the file is never
// written over. Keys it does not know are written back.

typedef enum {
    ProbeUi_Auto = 0,
    ProbeUi_On,
    ProbeUi_Off,
} ProbeUiMode;

#define PROBE_CONF_SCHEMA 1u
#define PROBE_CONF_KEEP   256

typedef struct {
    ProbeMask   mask;
    ProbeMask   acts;        // `acts=`: used by a headless run, ignored by the screen (which asks)
    ProbeUiMode ui;
    bool        found;       // a file was read
    bool        may_write;   // false: newer schema, or lines lost
    char        kept[PROBE_CONF_KEEP];
    size_t      kept_len;
    bool        kept_overflow;
    uint32_t    schema;
    size_t      skipped;
} ProbeConf;

void   probe_conf_defaults(ProbeConf *conf);
void   probe_conf_parse(ProbeConf *conf, const char *text, size_t len);   // NULL text: the defaults
// The file's text for `conf` with `mask` as the selection; 0 when it does not fit.
size_t probe_conf_write(const ProbeConf *conf, ProbeMask mask, char *out, size_t cap);

// The screen froze the last time it was started if the state file still says
// "begin" (it says "ok" once a frame was drawn, "done" after a clean exit). A
// frozen start makes the next one headless, on a build whose screen is not
// proven; `ui=on` overrides it.
bool probe_ui_wanted(ProbeUiMode mode, const char *state_text, bool screen_proven);

// ---- a run ----

typedef enum {
    ProbeRun_Off = 0,       // not selected
    ProbeRun_Pending,
    ProbeRun_Running,
    ProbeRun_Ok,           // no line above Info
    ProbeRun_Warn,         // at least one W line: a refusal, which is an answer
    ProbeRun_Fail,         // at least one E line
    ProbeRun_Skipped,      // the person skipped it, or the system asked to close
} ProbeRunStatus;

#define PROBE_RESULT_MAX 44
#define PROBE_TAIL_LINES 8
#define PROBE_TAIL_WIDTH 78

typedef struct {
    ProbeRunStatus status[PROBE_TEST_MAX];
    char           result[PROBE_TEST_MAX][PROBE_RESULT_MAX];   // the verdict a trial states ("GO", "BLOCKED")
    unsigned       errors[PROBE_TEST_MAX], warnings[PROBE_TEST_MAX];
    uint32_t       ms[PROBE_TEST_MAX];
    unsigned       base_errors, base_warnings;
    size_t         current;                  // PROBE_TEST_COUNT when none
    ProbeMask      mask;
    char           tail[PROBE_TAIL_LINES][PROBE_TAIL_WIDTH + 1];
    unsigned       tail_total;
    uint32_t       total_ms;
} ProbeRun;

void probe_run_init(ProbeRun *run, ProbeMask mask);
void probe_run_begin(ProbeRun *run, size_t index, const ProbeLog *log);
void probe_run_end(ProbeRun *run, size_t index, const ProbeLog *log, bool skipped, uint32_t elapsed_ms);
void probe_run_result(ProbeRun *run, size_t index, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
// The newest log line, for the screen's tail (the "[ms] " prefix and the line
// break dropped, cut to the width).
void probe_run_tail(ProbeRun *run, const char *line, size_t len);

const char *probe_run_status_name(ProbeRunStatus status);   // "ok", "warn", "FAIL", "skip", "..."
// "ok" / "WARN" / "FAIL" over the whole run: the worst status of a trial that ran.
ProbeRunStatus probe_run_worst(const ProbeRun *run);

// ---- the frames (plain text, 80 columns, no escape codes) ----

// The list: a cursor, a box per trial, the cost of the selection, the keys.
// `notice` (may be NULL) is a line under the list ("SD log: …").
size_t probe_ui_menu(char *out, size_t cap, const char *flavor, const char *version, ProbeMask mask, size_t cursor, const char *notice);
// The confirmation of a trial that acts: what it does, then the two keys.
size_t probe_ui_confirm(char *out, size_t cap, size_t index);
// A run in progress, or its end: one row per trial with its status and verdict, then the newest lines.
size_t probe_ui_run(char *out, size_t cap, const char *flavor, const ProbeRun *run, bool finished, const char *report_path);

// The report written to the SD: a summary a person can paste into the issue,
// the log being the detail.
size_t probe_report(char *out, size_t cap, const char *flavor, const char *version, const ProbeRun *run, unsigned log_lines);

#ifdef __cplusplus
}
#endif
