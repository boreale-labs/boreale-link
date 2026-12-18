// probe_text — see probe_text.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void probe_log_init(ProbeLog *log, ProbeSinkFn sink, void *ctx, ProbeClockFn clock)
{
    memset(log, 0, sizeof(*log));
    log->sink  = sink;
    log->ctx   = ctx;
    log->clock = clock;
}

static void emit(ProbeLog *log, const char *text, size_t len, bool cut)
{
    if (cut) log->cut++;
    log->lines++;
    if (log->sink) log->sink(log->ctx, text, len);
}

// Prefix, then the text, cut to the line size with the newline kept.
static void line(ProbeLog *log, const char *fmt, va_list ap)
{
    char buf[PROBE_LINE_MAX];
    int  at = 0;
    if (log->clock) {
        at = snprintf(buf, sizeof(buf), "[%7llu ms] ", (unsigned long long)log->clock());
        if (at < 0) at = 0;
    }
    int n = vsnprintf(buf + at, sizeof(buf) - (size_t)at, fmt, ap);
    bool cut = false;
    if (n < 0) n = 0;
    size_t len = (size_t)at + (size_t)n;
    if (len > sizeof(buf) - 2) {
        len = sizeof(buf) - 2;
        cut = true;
    }
    buf[len++] = '\n';
    buf[len]   = '\0';
    emit(log, buf, len, cut);
}

void probe_log(ProbeLog *log, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    line(log, fmt, ap);
    va_end(ap);
}

void probe_log_block(ProbeLog *log, const char *tag, const char *block)
{
    if (!block) return;
    const char *p = block;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t n = eol ? (size_t)(eol - p) : strlen(p);
        if (n > 0 || eol) probe_log(log, "%s%s%.*s", tag ? tag : "", tag ? " " : "", (int)n, p);
        if (!eol) break;
        p = eol + 1;
    }
}

void probe_rc_text(uint32_t rc, char *out, size_t size)
{
    if (!out || !size) return;
    if (rc == 0) {
        snprintf(out, size, "0x00000000 ok");
        return;
    }
    snprintf(out, size, "0x%08X (%04u-%04u)", (unsigned)rc, 2000u + (rc & 0x1FFu), (rc >> 9) & 0x1FFFu);
}

// sm's own results, module 21 (Atmosphère's sm::Result*): 2021-0001 out of
// processes, -0002 not initialized, -0003 out of sessions, -0004 already
// registered, -0006 invalid service name, -0007 not registered, -0008 not
// allowed, -0009 access control too large.
const char *probe_sm_hint(uint32_t rc)
{
    if ((rc & 0x1FFu) != 21u) return NULL;
    switch ((rc >> 9) & 0x1FFFu) {
    case 1: return "out of processes";
    case 2: return "sm not initialized";
    case 3: return "out of sessions";
    case 4: return "already registered";
    case 6: return "invalid service name";
    case 7: return "service not registered";
    case 8: return "not allowed";
    case 9: return "access control too large";
    default: return NULL;
    }
}

// Cheap and inert ones first, then the parental-control and play-log
// services PlayGuard lives on, the system clock and settings, the network,
// the process managers and the rest. Only opened and closed: no command.
const char *const PROBE_SERVICE_NAMES[] = {
    "set:sys", "set",     "psm",    "ts",     "apm",
    "pctl:s",  "pctl:r",  "pctl:a", "pctl",
    "pdm:qry", "pdm:ntfy",
    "ns:am2",  "ns:ec",   "acc:u0", "acc:u1",
    "time:u",  "time:s",  "time:a",
    "nifm:u",  "nifm:s",  "nifm:a", "bsd:u",  "bsd:s",  "ssl",    "sfdnsres",
    "spl:",    "pm:info", "pm:dmnt", "capsa",  "avm",    "es",
    "hid",     "hid:sys", "fsp-srv", "lr",     "ldr:ro",
};
const size_t PROBE_SERVICE_COUNT = sizeof(PROBE_SERVICE_NAMES) / sizeof(PROBE_SERVICE_NAMES[0]);

static bool opened(const ProbeService *s)
{
    return s->tried && s->rc == 0;
}

void probe_verdict(const ProbeService *services, size_t count, ProbeVerdict *out)
{
    memset(out, 0, sizeof(*out));
    for (size_t i = 0; services && i < count; i++) {
        const ProbeService *s = &services[i];
        if (!s->tried) continue;
        out->tried++;
        if (opened(s)) out->opened++; else out->refused++;
        if (!opened(s) || !s->name) continue;
        if (strncmp(s->name, "pctl", 4) == 0) out->pctl = true;
        if (strcmp(s->name, "pdm:qry") == 0) out->pdm = true;
        if (strcmp(s->name, "ns:am2") == 0) out->ns = true;
    }
    if (out->pctl && out->pdm) out->kind = ProbeVerdict_Go;
    else if (out->pctl || out->pdm || out->opened > 0) out->kind = ProbeVerdict_Partial;
    else out->kind = ProbeVerdict_NoGo;
}

const char *probe_verdict_name(ProbeVerdictKind kind)
{
    switch (kind) {
    case ProbeVerdict_Go:      return "GO";
    case ProbeVerdict_Partial: return "PARTIAL";
    default:                   return "NO-GO";
    }
}
