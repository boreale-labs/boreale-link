// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_trace.h"

#include <stdarg.h>
#include <stdio.h>

volatile int bl_trace_threshold = -1;
static BlTraceSink s_sink;
static volatile int s_level = BL_LOG_INFO;

void bl_trace_set(BlTraceSink sink)
{
    s_sink = sink;
    bl_trace_threshold = sink ? s_level : -1;
}

void bl_trace_level_set(BlLogLevel level)
{
    s_level = (int)level;
    if (s_sink) bl_trace_threshold = (int)level;
}

void bl_trace_emit(BlLogLevel level, const char *module, const char *fmt, ...)
{
    BlTraceSink sink = s_sink;
    if (!sink) return;
    char text[BL_LOG_LINE_MAX - 32];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    sink(level, module, text);
}

BlLogLevel bl_trace_fail_level(BlTraceFail *f, uint32_t rc, BlLogLevel level)
{
    if (rc && rc == f->rc && (int)level >= f->level) return BL_LOG_VERBOSE;
    f->rc = rc;
    f->level = (int)level;
    return level;
}

const char *bl_trace_sm_hint(uint32_t rc)
{
    switch (rc) {
    case 0x0615: return ": too many sessions are open on this service";
    case 0x0815: return ": another program already offers this service";
    case 0x0A15: return ": the console has no room for another service";
    case BL_RC_SM_NOT_ALLOWED: return ": this program's service list does not allow it";
    default:     return "";
    }
}
