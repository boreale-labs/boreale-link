// probe_view — what the probe's screen draws: the list of trials, the
// confirmation of a trial that acts, and a run (header, timed log, progress
// bar). Dark cards, a coloured log and a bar at the bottom, in the manner of
// Civ-Autoloader's panel (MIT, see probe/THIRD_PARTY_NOTICES.md); the layout
// and the texts are ours. Pure C over a Canvas, so the host tests draw frames
// and can save them as images.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stddef.h>

#include "probe_font.h"
#include "probe_gfx.h"
#include "probe_menu.h"

#ifdef __cplusplus
extern "C" {
#endif

// The frame is laid out in 1280x720 and scaled to the canvas.
void probe_view_menu(Canvas *canvas, Font *font, const char *flavor, const char *version, ProbeMask mask, ProbeMask crashed, size_t cursor, const char *notice);
// Over the list: what the trial does, then the two keys.
void probe_view_confirm(Canvas *canvas, Font *font, size_t index);
void probe_view_run(Canvas *canvas, Font *font, const char *flavor, const char *version, const ProbeRun *run, bool finished);

// A text file read on the console (the last report), from line `first`. Returns
// the number of lines of the text, so the caller can keep the scroll in range.
size_t probe_view_text(Canvas *canvas, Font *font, const char *flavor, const char *version, const char *title, const char *text, size_t first);
// The most lines probe_view_text shows at once.
#define PROBE_VIEW_TEXT_ROWS 26

// Done and selected trials, for the bar: 0..100.
unsigned probe_view_percent(const ProbeRun *run);

#ifdef __cplusplus
}
#endif
