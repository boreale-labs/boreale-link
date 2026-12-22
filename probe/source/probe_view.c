// probe_view — see probe_view.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_view.h"

#include <stdio.h>
#include <string.h>

// The palette: near-black page, slightly lighter cards, a yellow for the step a
// trial begins, green for a verdict, orange and red for a refusal and an error.
#define C_BG_TOP    rgba(14, 14, 15, 255)
#define C_BG_BOTTOM rgba(10, 10, 11, 255)
#define C_CARD      rgba(22, 22, 24, 255)
#define C_BORDER    rgba(38, 38, 42, 255)
#define C_TEXT      rgba(232, 232, 234, 255)
#define C_DIM       rgba(112, 112, 118, 255)
#define C_YELLOW    rgba(240, 192, 48, 255)
#define C_GREEN     rgba(52, 211, 153, 255)
#define C_ORANGE    rgba(251, 146, 60, 255)
#define C_RED       rgba(248, 113, 113, 255)
#define C_TRACK     rgba(38, 38, 42, 255)
#define C_SELECT    rgba(34, 34, 40, 255)

#define PAGE_W 1280
#define PAGE_H 720
#define MARGIN 24

static void frame_begin(Canvas *canvas)
{
    float sw = (float)canvas->width / (float)PAGE_W;
    float sh = (float)canvas->height / (float)PAGE_H;
    const float scale = sw < sh ? sw : sh;
    gfx_set_transform(scale, (canvas->width - (int)((float)PAGE_W * scale)) / 2, (canvas->height - (int)((float)PAGE_H * scale)) / 2);
    gfx_fill_gradient(canvas, C_BG_TOP, C_BG_BOTTOM);
}

// The logo, small: the icon's frame in the aurora's colours round the night sky,
// and a probe's pulse across it. Drawn from rectangles, so the screen needs no image.
static void mark(Canvas *canvas, int x, int y)
{
    gfx_round_rect(canvas, x, y, 36, 36, 9, rgba(0, 255, 204, 255));
    gfx_round_rect(canvas, x + 2, y + 2, 32, 32, 7, rgba(51, 187, 255, 255));
    gfx_round_rect(canvas, x + 4, y + 4, 28, 28, 6, rgba(11, 20, 48, 255));
    gfx_rect(canvas, x + 7, y + 19, 6, 2, rgba(232, 238, 247, 255));
    gfx_rect(canvas, x + 13, y + 11, 2, 10, rgba(0, 255, 204, 255));
    gfx_rect(canvas, x + 15, y + 11, 2, 2, rgba(0, 255, 204, 255));
    gfx_rect(canvas, x + 17, y + 11, 2, 18, rgba(0, 255, 204, 255));
    gfx_rect(canvas, x + 19, y + 27, 2, 2, rgba(0, 255, 204, 255));
    gfx_rect(canvas, x + 21, y + 17, 2, 12, rgba(0, 255, 204, 255));
    gfx_rect(canvas, x + 23, y + 19, 6, 2, rgba(232, 238, 247, 255));
}

static void header(Canvas *canvas, Font *font, const char *flavor, const char *version, const char *status, uint32_t status_color)
{
    gfx_card(canvas, MARGIN, MARGIN, PAGE_W - 2 * MARGIN, 52, 10, C_CARD, C_BORDER);
    mark(canvas, MARGIN + 12, MARGIN + 8);
    int x = MARGIN + 12 + 36 + 14;
    font_draw(font, canvas, x, MARGIN + 14, "Boreale probe", 17, C_TEXT, 0, true);
    x += font_width(font, "Boreale probe", 17) + 18;
    char buf[64];
    snprintf(buf, sizeof(buf), "%s  %s", version ? version : "?", flavor ? flavor : "?");
    font_draw(font, canvas, x, MARGIN + 16, buf, 14, C_DIM, 0, false);
    const int w = font_width(font, status, 15);
    font_draw(font, canvas, PAGE_W - MARGIN - 22 - w, MARGIN + 15, status, 15, status_color, 0, false);
}

static void log_card(Canvas *canvas)
{
    gfx_card(canvas, MARGIN, 90, PAGE_W - 2 * MARGIN, 518, 10, C_CARD, C_BORDER);
}

static void footer_card(Canvas *canvas)
{
    gfx_card(canvas, MARGIN, 620, PAGE_W - 2 * MARGIN, 76, 10, C_CARD, C_BORDER);
}

// Draws `text` word-wrapped in `width`, returns the y after the last line.
static int wrapped(Canvas *canvas, Font *font, int x, int y, int width, const char *text, int size, uint32_t color)
{
    char line[256];
    const char *p = text;
    const int pitch = size + 6;
    while (*p) {
        while (*p == ' ') p++;
        size_t n = 0, last_space = 0;
        line[0] = '\0';
        while (n < sizeof(line) - 1 && p[n]) {
            if (p[n] == ' ') last_space = n;
            memcpy(line, p, n + 1);
            line[n + 1] = '\0';
            if (font_width(font, line, size) > width) {
                n = last_space ? last_space : n;
                break;
            }
            n++;
        }
        memcpy(line, p, n);
        line[n] = '\0';
        font_draw(font, canvas, x, y, line, size, color, 0, false);
        y += pitch;
        p += n;
    }
    return y;
}

static void hint(Canvas *canvas, Font *font, int *x, int y, const char *key, const char *label)
{
    const int kw = font_width(font, key, 13) + 18;
    gfx_round_rect(canvas, *x, y, kw, 24, 6, C_TRACK);
    font_draw(font, canvas, *x + 9, y + 4, key, 13, C_TEXT, 0, true);
    font_draw(font, canvas, *x + kw + 8, y + 3, label, 14, C_DIM, 0, false);
    *x += kw + 8 + font_width(font, label, 14) + 26;
}

// ---- the list ----

void probe_view_menu(Canvas *canvas, Font *font, const char *flavor, const char *version, ProbeMask mask, ProbeMask crashed, size_t cursor, const char *notice)
{
    frame_begin(canvas);
    header(canvas, font, flavor, version, "ready", C_GREEN);
    log_card(canvas);

    const int x0 = MARGIN + 22, pitch = 28;
    int y = 106;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        const ProbeTestInfo *t = &PROBE_TESTS[i];
        const bool on = probe_mask_has(mask, i);
        if (i == cursor) gfx_round_rect(canvas, MARGIN + 10, y - 3, PAGE_W - 2 * MARGIN - 20, pitch - 2, 8, C_SELECT);
        // the box
        gfx_round_rect(canvas, x0, y + 3, 18, 18, 5, on ? (t->locked ? C_DIM : C_GREEN) : C_TRACK);
        if (!on) gfx_round_rect(canvas, x0 + 2, y + 5, 14, 14, 4, C_CARD);
        font_draw(font, canvas, x0 + 36, y + 2, t->id, 15, C_YELLOW, 0, true);
        font_draw(font, canvas, x0 + 100, y + 2, t->title, 15, t->locked ? C_DIM : C_TEXT, 0, false);
        if (probe_mask_has(crashed, i)) {
            gfx_pill(canvas, PAGE_W - MARGIN - 130, y + 2, 98, 20, C_RED);
            font_draw(font, canvas, PAGE_W - MARGIN - 120, y + 4, "fell last run", 13, rgba(20, 6, 6, 255), 0, true);
        } else if (t->warning) {
            gfx_pill(canvas, PAGE_W - MARGIN - 130, y + 2, 98, 20, C_ORANGE);
            font_draw(font, canvas, PAGE_W - MARGIN - 118, y + 4, "acts", 13, rgba(20, 14, 6, 255), 0, true);
        } else if (t->person) {
            gfx_pill(canvas, PAGE_W - MARGIN - 130, y + 2, 98, 20, C_TRACK);
            font_draw(font, canvas, PAGE_W - MARGIN - 120, y + 4, "needs you", 13, C_TEXT, 0, false);
        } else if (t->seconds) {
            char s[16];
            snprintf(s, sizeof(s), "%us", (unsigned)t->seconds);
            const int w = font_width(font, s, 13);
            font_draw(font, canvas, PAGE_W - MARGIN - 32 - w, y + 4, s, 13, C_DIM, 0, false);
        }
        y += pitch;
    }
    y += 10;
    if (cursor < PROBE_TEST_COUNT && PROBE_TESTS[cursor].warning)
        y = wrapped(canvas, font, x0, y, PAGE_W - 2 * MARGIN - 60, PROBE_TESTS[cursor].warning, 14, C_ORANGE);
    if (notice && *notice) y = wrapped(canvas, font, x0, y + 4, PAGE_W - 2 * MARGIN - 60, notice, 14, C_DIM);

    footer_card(canvas);
    char sel[96];
    snprintf(sel, sizeof(sel), "%u selected, about %u s", probe_mask_count(mask), probe_mask_seconds(mask));
    font_draw(font, canvas, x0, 634, sel, 16, C_TEXT, 0, true);
    int x = x0;
    const int hy = 662;
    hint(canvas, font, &x, hy, "Up Down", "move");
    hint(canvas, font, &x, hy, "A", "tick");
    hint(canvas, font, &x, hy, "X", "defaults");
    hint(canvas, font, &x, hy, "Y", "every read");
    hint(canvas, font, &x, hy, "L", "last report");
    hint(canvas, font, &x, hy, "R", "about");
    hint(canvas, font, &x, hy, "+", "run");
    hint(canvas, font, &x, hy, "B", "quit");
}

void probe_view_confirm(Canvas *canvas, Font *font, size_t index)
{
    if (!probe_test_acts(index)) return;
    const int w = 780, h = 330, x = (PAGE_W - w) / 2, y = (PAGE_H - h) / 2;
    gfx_card(canvas, x - 6, y - 6, w + 12, h + 12, 16, rgba(8, 8, 9, 255), rgba(8, 8, 9, 255));
    gfx_card(canvas, x, y, w, h, 12, C_CARD, C_ORANGE);
    char title[160];
    snprintf(title, sizeof(title), "%s  %s", PROBE_TESTS[index].id, PROBE_TESTS[index].title);
    font_draw(font, canvas, x + 28, y + 24, "This one is not a read", 20, C_ORANGE, 0, true);
    font_draw(font, canvas, x + 28, y + 58, title, 15, C_DIM, w - 56, false);
    int ty = wrapped(canvas, font, x + 28, y + 100, w - 56, PROBE_TESTS[index].warning, 16, C_TEXT);
    wrapped(canvas, font, x + 28, ty + 10, w - 56, "It undoes itself in the function that does it, and it has not been run on every firmware. If you worry about this console, leave it unticked.", 14, C_DIM);
    int hx = x + 28;
    hint(canvas, font, &hx, y + h - 46, "A", "tick it for this run");
    hint(canvas, font, &hx, y + h - 46, "B", "leave it unticked");
}

// ---- a run ----

unsigned probe_view_percent(const ProbeRun *run)
{
    unsigned total = 0, done = 0;
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
        const ProbeRunStatus s = run->status[i];
        if (s == ProbeRun_Off) continue;
        total++;
        if (s == ProbeRun_Ok || s == ProbeRun_Warn || s == ProbeRun_Fail || s == ProbeRun_Skipped) done++;
    }
    return total ? done * 100u / total : 0;
}

static uint32_t line_color(char level, const char *text, bool *bold)
{
    *bold = false;
    if (level == 'E') return C_RED;
    if (level == 'W') return C_ORANGE;
    if (!strncmp(text, "begin ", 6)) {
        *bold = true;
        return C_YELLOW;
    }
    if (strstr(text, "verdict") || !strncmp(text, "done ", 5)) {
        *bold = true;
        return C_GREEN;
    }
    if (level == 'D' || level == 'V') return C_DIM;
    return C_TEXT;
}

void probe_view_run(Canvas *canvas, Font *font, const char *flavor, const char *version, const ProbeRun *run, bool finished)
{
    frame_begin(canvas);
    const ProbeRunStatus worst = probe_run_worst(run);
    header(canvas, font, flavor, version, finished ? "finished" : "running", finished ? (worst == ProbeRun_Fail ? C_RED : C_GREEN) : C_YELLOW);
    log_card(canvas);

    const int x0 = MARGIN + 22, pitch = 20, lines = 24;
    const unsigned shown = run->tail_total < (unsigned)lines ? run->tail_total : (unsigned)lines;
    int y = 104;
    for (unsigned k = 0; k < shown; k++) {
        const unsigned at = (run->tail_total - shown + k) % PROBE_TAIL_LINES;
        char ts[16];
        const unsigned s = run->tail_ms[at] / 1000u;
        snprintf(ts, sizeof(ts), "%02u:%02u.%01u", s / 60u, s % 60u, (run->tail_ms[at] % 1000u) / 100u);
        font_draw(font, canvas, x0, y, ts, 14, C_DIM, 0, false);
        bool bold;
        const uint32_t color = line_color(run->tail_level[at], run->tail[at], &bold);
        font_draw(font, canvas, x0 + 74, y, run->tail[at], 14, color, PAGE_W - 2 * MARGIN - 74 - 44, bold);
        y += pitch;
    }

    footer_card(canvas);
    char msg[160];
    if (finished) {
        unsigned e = 0, w = 0;
        for (size_t i = 0; i < PROBE_TEST_COUNT; i++) {
            e += run->errors[i];
            w += run->warnings[i];
        }
        snprintf(msg, sizeof(msg), "Finished: %s  (%u errors, %u warnings). Report and log are on the SD card.", probe_run_status_name(worst), e, w);
    } else if (run->current < PROBE_TEST_COUNT) {
        snprintf(msg, sizeof(msg), "%s  %s", PROBE_TESTS[run->current].id, PROBE_TESTS[run->current].title);
    } else {
        snprintf(msg, sizeof(msg), "Starting...");
    }
    font_draw(font, canvas, x0, 632, msg, 16, C_TEXT, PAGE_W - 2 * MARGIN - 200, true);
    const unsigned pct = finished ? 100u : probe_view_percent(run);
    char p[16];
    snprintf(p, sizeof(p), "%u%%", pct);
    const int pw = font_width(font, p, 14);
    font_draw(font, canvas, PAGE_W - MARGIN - 22 - pw, 633, p, 14, finished && worst != ProbeRun_Fail ? C_GREEN : C_DIM, 0, false);
    if (finished) {
        int hx = x0;
        hint(canvas, font, &hx, 662, "A", "back to the list");
        hint(canvas, font, &hx, 662, "+", "quit");
        return;
    }
    const int bx = x0, bw = PAGE_W - 2 * MARGIN - 44;
    gfx_pill(canvas, bx, 666, bw, 10, C_TRACK);
    if (pct) gfx_pill(canvas, bx, 666, bw * (int)pct / 100 < 10 ? 10 : bw * (int)pct / 100, 10, C_GREEN);
}

// ---- a text file ----

size_t probe_view_text(Canvas *canvas, Font *font, const char *flavor, const char *version, const char *title, const char *text, size_t first)
{
    frame_begin(canvas);
    header(canvas, font, flavor, version, title ? title : "report", C_DIM);
    log_card(canvas);
    size_t total = 0, row = 0;
    const int x0 = MARGIN + 22, pitch = 19;
    int y = 104;
    for (const char *p = text ? text : ""; *p; total++) {
        const char *end = strchr(p, '\n');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (total >= first && row < PROBE_VIEW_TEXT_ROWS) {
            char line[200];
            const size_t k = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
            memcpy(line, p, k);
            line[k] = '\0';
            if (k) font_draw(font, canvas, x0, y, line, 14, strncmp(line, "Overall", 7) == 0 ? C_YELLOW : C_TEXT, PAGE_W - 2 * MARGIN - 44, false);
            y += pitch;
            row++;
        }
        p += n + (end ? 1 : 0);
    }
    if (!total) font_draw(font, canvas, x0, 104, "There is no report on the SD card yet: run the probe once.", 15, C_DIM, 0, false);
    footer_card(canvas);
    char pos[64];
    snprintf(pos, sizeof(pos), "lines %u-%u of %u", (unsigned)(total ? first + 1 : 0), (unsigned)(first + row), (unsigned)total);
    font_draw(font, canvas, x0, 634, pos, 16, C_TEXT, 0, true);
    int x = x0;
    hint(canvas, font, &x, 662, "Up Down", "scroll");
    hint(canvas, font, &x, 662, "B", "back");
    return total;
}
