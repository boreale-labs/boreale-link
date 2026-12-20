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

// Done and selected trials, for the bar: 0..100.
unsigned probe_view_percent(const ProbeRun *run);

#ifdef __cplusplus
}
#endif
