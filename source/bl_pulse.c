// bl_pulse — the agent's life marks, to date a console that froze.
// See bl_pulse.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_pulse.h"

#include <stdio.h>
#include <string.h>

void bl_pulse_init(BlPulse *p)
{
    memset(p, 0, sizeof(*p));
}

BlPulseWhy bl_pulse_round(BlPulse *p, uint64_t now_ms, bool link_up)
{
    BlPulseWhy why = BlPulse_None;
    if (!p->prev_ms) {
        why = BlPulse_Start;
        p->since_ms = now_ms;
    } else if (now_ms > p->prev_ms && now_ms - p->prev_ms > (uint64_t)BL_PULSE_ROUND_MS + BL_PULSE_ASLEEP_MS) {
        why = BlPulse_Wake;
        p->slept_ms = now_ms - p->prev_ms - BL_PULSE_ROUND_MS;
        p->since_ms = now_ms;
        p->wakes++;
    } else if (link_up != p->link_up) {
        why = BlPulse_Link;
    } else {
        const uint64_t since = now_ms > p->since_ms ? now_ms - p->since_ms : 0;
        const uint64_t every = since < BL_PULSE_FAST_MS ? BL_PULSE_ROUND_MS : BL_PULSE_SLOW_MS;
        // Half a round of slack: a ticker a few milliseconds early still beats.
        if (now_ms + BL_PULSE_ROUND_MS / 2 >= p->marked_ms + every) why = BlPulse_Beat;
    }
    p->prev_ms = now_ms ? now_ms : 1;
    if (why != BlPulse_None) {
        p->marked_ms = now_ms;
        p->link_up = link_up;
    }
    return why;
}

const char *bl_pulse_why_name(BlPulseWhy why)
{
    switch (why) {
    case BlPulse_Start: return "start";
    case BlPulse_Wake:  return "wake";
    case BlPulse_Link:  return "link";
    case BlPulse_Beat:  return "beat";
    default:            return "none";
    }
}

size_t bl_pulse_line(const BlPulse *p, BlPulseWhy why, uint64_t now_ms, const char *stamp, uint64_t loop_age_ms,
                     const char *phase, const char *read, uint64_t read_ms, char *out, size_t cap)
{
    if (!cap) return 0;
    char span[40], reading[72];
    if (why == BlPulse_Wake)
        snprintf(span, sizeof(span), "slept=%llus", (unsigned long long)(p->slept_ms / 1000));
    else
        snprintf(span, sizeof(span), "awake=%llus", (unsigned long long)((now_ms > p->since_ms ? now_ms - p->since_ms : 0) / 1000));
    if (read && *read) snprintf(reading, sizeof(reading), "%llus \"%.48s\"", (unsigned long long)(read_ms / 1000), read);
    else snprintf(reading, sizeof(reading), "idle");
    const int n = snprintf(out, cap, "%s %-5s wakes=%u %s link=%s loop=%llus \"%.48s\" read=%s",
                           stamp && *stamp ? stamp : "(time unknown)", bl_pulse_why_name(why), (unsigned)p->wakes, span,
                           p->link_up ? "up" : "down", (unsigned long long)(loop_age_ms / 1000), phase && *phase ? phase : "?",
                           reading);
    if (n < 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}
