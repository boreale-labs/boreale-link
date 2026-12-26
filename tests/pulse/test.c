// bl_pulse: when a life mark is due, what a wake is, and the mark's line.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "bl_pulse.h"
#include "check.h"

#define R BL_PULSE_ROUND_MS

static void test_start_then_fast_then_slow(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    uint64_t t = 7000;
    CHECK(bl_pulse_round(&p, t, false) == BlPulse_Start);
    // Every round for the two minutes after the start.
    for (t += R; t < 7000 + BL_PULSE_FAST_MS; t += R) CHECK(bl_pulse_round(&p, t, false) == BlPulse_Beat);
    // Then one mark a minute: the rounds between write nothing.
    unsigned beats = 0, rounds = 0;
    for (; t < 7000 + BL_PULSE_FAST_MS + 10 * BL_PULSE_SLOW_MS; t += R, rounds++)
        if (bl_pulse_round(&p, t, false) == BlPulse_Beat) beats++;
    CHECK(rounds == 120 && beats == 10);
    CHECK(p.wakes == 0);
}

static void test_a_round_a_little_late_is_no_wake(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    bl_pulse_round(&p, 1000, true);
    CHECK(bl_pulse_round(&p, 1000 + R + BL_PULSE_ASLEEP_MS, true) != BlPulse_Wake);   // exactly the limit
    CHECK(p.wakes == 0);
    CHECK(bl_pulse_round(&p, 1000 + 2 * R + 2 * BL_PULSE_ASLEEP_MS + 1, true) == BlPulse_Wake);
    CHECK(p.wakes == 1 && p.slept_ms == BL_PULSE_ASLEEP_MS + 1);
}

static void test_wake_counts_and_beats_fast_again(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    uint64_t t = 1000;
    bl_pulse_round(&p, t, true);
    for (int i = 0; i < 60; i++) bl_pulse_round(&p, t += R, true);   // five minutes awake: slow beats by now
    CHECK(bl_pulse_round(&p, t += R, true) == BlPulse_None);
    // 2 446 s asleep, then the threads run on.
    t += 2446000 + R;
    CHECK(bl_pulse_round(&p, t, false) == BlPulse_Wake);
    CHECK(p.wakes == 1 && p.slept_ms == 2446000 && !p.link_up);
    CHECK(bl_pulse_round(&p, t += R, false) == BlPulse_Beat);   // every round again
    CHECK(bl_pulse_round(&p, t += R, true) == BlPulse_Link);    // the link is back
    CHECK(p.link_up);
    CHECK(bl_pulse_round(&p, t += R, true) == BlPulse_Beat);
    // A second sleep right after: the wake wins over the link going down.
    t += 23000 + R;
    CHECK(bl_pulse_round(&p, t, false) == BlPulse_Wake);
    CHECK(p.wakes == 2 && p.slept_ms == 23000 && !p.link_up);
}

static void test_link_change_marks_at_once(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    uint64_t t = 1000;
    bl_pulse_round(&p, t, true);
    for (int i = 0; i < 40; i++) bl_pulse_round(&p, t += R, true);
    CHECK(bl_pulse_round(&p, t += R, true) == BlPulse_None);
    CHECK(bl_pulse_round(&p, t += R, false) == BlPulse_Link);   // lost between two slow beats
    CHECK(bl_pulse_round(&p, t += R, false) == BlPulse_None);   // said once
}

static void test_lines(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    char line[BL_PULSE_LINE_MAX + 1];
    BlPulseWhy why = bl_pulse_round(&p, 1000, false);
    size_t n = bl_pulse_line(&p, why, 1000, "2026-12-24 13:39:02", 0, "start-up", NULL, 0, line, sizeof(line));
    CHECK(n == strlen(line));
    CHECK(!strcmp(line, "2026-12-24 13:39:02 start wakes=0 awake=0s link=down loop=0s \"start-up\" read=idle"));
    why = bl_pulse_round(&p, 1000 + R, true);
    bl_pulse_line(&p, why, 1000 + R, "2026-12-24 13:39:07", 1200, "the link (network)", "omm", 4100, line, sizeof(line));
    CHECK(!strcmp(line, "2026-12-24 13:39:07 link  wakes=0 awake=5s link=up loop=1s \"the link (network)\" read=4s \"omm\""));
    const uint64_t woke = 1000 + 2 * R + 158000;
    why = bl_pulse_round(&p, woke, false);
    bl_pulse_line(&p, why, woke, "2026-12-24 14:43:10", 163000, "waiting", NULL, 0, line, sizeof(line));
    CHECK(!strcmp(line, "2026-12-24 14:43:10 wake  wakes=1 slept=158s link=down loop=163s \"waiting\" read=idle"));
    why = bl_pulse_round(&p, woke + R, false);
    bl_pulse_line(&p, why, woke + R, NULL, 0, NULL, "", 0, line, sizeof(line));
    CHECK(!strcmp(line, "(time unknown) beat  wakes=1 awake=5s link=down loop=0s \"?\" read=idle"));
}

static void test_line_fits_or_is_empty(void)
{
    BlPulse p;
    bl_pulse_init(&p);
    bl_pulse_round(&p, 1000, true);
    char small[24], line[BL_PULSE_LINE_MAX + 1];
    CHECK(bl_pulse_line(&p, BlPulse_Beat, 1000, "2026-12-24 13:39:02", 0, "waiting", NULL, 0, small, sizeof(small)) == 0);
    CHECK(small[0] == '\0');
    CHECK(bl_pulse_line(&p, BlPulse_Beat, 1000, "2026-12-24 13:39:02", 0, "waiting", NULL, 0, small, 0) == 0);
    // The longest words a caller has, and counters at their widest: still a whole line.
    p.wakes = 4000000000u;
    const char *long_word = "0123456789012345678901234567890123456789012345678901234567890123456789";
    const size_t n = bl_pulse_line(&p, BlPulse_Beat, UINT64_MAX, "2026-12-24 13:39:02", UINT64_MAX, long_word, long_word, UINT64_MAX,
                                   line, sizeof(line));
    CHECK(n && n <= BL_PULSE_LINE_MAX);
}

int main(void)
{
    test_start_then_fast_then_slow();
    test_a_round_a_little_late_is_no_wake();
    test_wake_counts_and_beats_fast_again();
    test_link_change_marks_at_once();
    test_lines();
    test_line_fits_or_is_empty();
    return CHECK_DONE("bl_pulse");
}
