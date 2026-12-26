// bl_pulse — the agent's life marks, to date a console that froze.
// A sysmodule that does not register with the system's power management
// (psc) is never told that the console is about to sleep: its threads just
// stop, and run on at the wake. What it can do is leave a short, regular
// mark on the card while it runs, so that the last one says when it last
// did, and what it saw then (the link, where the loop was, a read under
// way). A round that comes far later than its period is a wake, and says how
// long the console slept. Nothing here can tell a sleep before it happens:
// a freeze on the way to sleep and a sleep that never ended leave the same
// last mark.
//
// A ticker calls bl_pulse_round() every BL_PULSE_ROUND_MS and writes a line
// (bl_pulse_line) when it returns a reason: at the start, at a wake, when the
// link comes up or goes down, and as a beat every round in the
// BL_PULSE_FAST_MS after a start or a wake (a console woken in its sleep is
// up for under a minute), then every BL_PULSE_SLOW_MS. Plain C, no
// allocation, one caller.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_PULSE_ROUND_MS  5000u     // the ticker's period
#define BL_PULSE_ASLEEP_MS 10000u    // a round later than this beyond its period is a wake
#define BL_PULSE_FAST_MS   120000u   // after a start or a wake: a beat every round
#define BL_PULSE_SLOW_MS   60000u    // then a beat this often
#define BL_PULSE_LINE_MAX  240       // a whole line, newline excluded

typedef enum {
    BlPulse_None = 0,   // nothing to write this round
    BlPulse_Start,      // the first round
    BlPulse_Wake,       // the round came late: the console slept
    BlPulse_Link,       // the link came up or went down
    BlPulse_Beat,       // the regular mark
} BlPulseWhy;

typedef struct {
    uint64_t prev_ms;      // the last round (0: none yet)
    uint64_t marked_ms;    // the last mark written
    uint64_t since_ms;     // the start, or the last wake
    uint64_t slept_ms;     // how long the last sleep was
    uint32_t wakes;        // wakes seen since the start
    bool     link_up;      // the link as last marked
} BlPulse;

void bl_pulse_init(BlPulse *p);

// A round at `now_ms` with the link up or down. Returns why a mark is due,
// BlPulse_None when none is. A wake wins over a link change in the same
// round (the mark says the link anyway).
BlPulseWhy bl_pulse_round(BlPulse *p, uint64_t now_ms, bool link_up);

// The word of a reason: "start", "wake", "link", "beat".
const char *bl_pulse_why_name(BlPulseWhy why);

// The mark's line (no newline), after the round that asked for it:
//
//     2026-12-24 14:43:10 wake  wakes=12 slept=158s link=down loop=0s "waiting" read=idle
//     2026-12-24 14:43:15 beat  wakes=12 awake=5s link=up loop=1s "the link (network)" read=4s "omm"
//
// `stamp` is the local date and time (NULL or empty: "(time unknown)");
// `loop_age_ms` how long ago the loop last turned and `phase` where it is;
// `read` the console read under way (NULL: none) for `read_ms`. Only times,
// counts and the caller's fixed words: nothing that names the console, its
// network or who plays. Returns the length, 0 when it does not fit.
size_t bl_pulse_line(const BlPulse *p, BlPulseWhy why, uint64_t now_ms, const char *stamp, uint64_t loop_age_ms,
                     const char *phase, const char *read, uint64_t read_ms, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
