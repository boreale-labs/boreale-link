// probe_text — the pure half of the console probe (probe/): the log line
// writer, the Result code names and the verdict over the services a session
// could open. No libnx, so the host tests feed it made-up results; the other
// half, probe_main.c, only calls the console and hands the answers here.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where a line goes: the SD log (one write per line, so a freeze keeps what
// came before it) and, on a build with a screen, the console.
typedef void (*ProbeSinkFn)(void *ctx, const char *text, size_t len);
// Milliseconds since the probe started; NULL leaves the lines without a time.
typedef uint64_t (*ProbeClockFn)(void);

#define PROBE_LINE_MAX 320   // longer lines are cut, and counted in `cut`

typedef struct {
    ProbeSinkFn  sink;
    void        *ctx;
    ProbeClockFn clock;
    unsigned     lines;
    unsigned     cut;
} ProbeLog;

void probe_log_init(ProbeLog *log, ProbeSinkFn sink, void *ctx, ProbeClockFn clock);

// One line: "[   1234 ms] text\n" (no prefix without a clock).
void probe_log(ProbeLog *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

// A block of text with its own line breaks (pctl_dump's report), each line
// under `tag`.
void probe_log_block(ProbeLog *log, const char *tag, const char *block);

// "0x00000415 (2021-0002)": the Result code and the number the system shows
// (2000 + module, then the description on four digits). 0 reads "0x00000000 ok".
void probe_rc_text(uint32_t rc, char *out, size_t size);

// What a refusal of sm means, as Atmosphère names them (module 21), or NULL
// when the code is not one of them. A hint only: the code is always logged.
const char *probe_sm_hint(uint32_t rc);

// ---- T1: which services a session can be opened on ----

typedef struct {
    const char *name;
    uint32_t    rc;
    bool        tried;
} ProbeService;

// The services PlayGuard reads or the probe watches, in the order the probe
// opens them (the ones a refusal would end the port first).
extern const char *const PROBE_SERVICE_NAMES[];
extern const size_t      PROBE_SERVICE_COUNT;

typedef enum {
    ProbeVerdict_NoGo = 0,   // neither pctl nor pdm opened
    ProbeVerdict_Partial,    // one of the two, or only others
    ProbeVerdict_Go,         // a pctl session and pdm:qry both opened
} ProbeVerdictKind;

typedef struct {
    unsigned tried, opened, refused;
    bool     pctl, pdm, ns;       // any pctl:* / pdm:qry / ns:am2 opened
    ProbeVerdictKind kind;
} ProbeVerdict;

void        probe_verdict(const ProbeService *services, size_t count, ProbeVerdict *out);
const char *probe_verdict_name(ProbeVerdictKind kind);   // "GO", "PARTIAL", "NO-GO"

#ifdef __cplusplus
}
#endif
