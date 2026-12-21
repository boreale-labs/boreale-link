// probe_gfx: a canvas of RGBA pixels and the few shapes the probe's screen is
// made of. Pure C, no libnx: the host tests draw into a buffer and can save it
// as an image. Adapted from Civ-Autoloader (MIT, see probe/THIRD_PARTY_NOTICES.md).
#pragma once

#include <stdint.h>

typedef struct Canvas {
    uint32_t *pixels;
    int width;
    int height;
    int stride;   // in pixels
} Canvas;

// R in the low byte, as the console's RGBA8888 framebuffer reads it.
static inline uint32_t rgba(int r, int g, int b, int a)
{
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

// Everything is drawn in a 1280x720 space: `scale` and the offset map it onto
// the real framebuffer (1.5 for 1080p), and centre it when the shapes differ.
void gfx_set_transform(float scale, int off_x, int off_y);
int  gfx_scaled(int value);

void gfx_fill_gradient(Canvas *canvas, uint32_t top, uint32_t bottom);
void gfx_rect(Canvas *canvas, int x, int y, int w, int h, uint32_t color);
void gfx_round_rect(Canvas *canvas, int x, int y, int w, int h, int radius, uint32_t color);
void gfx_card(Canvas *canvas, int x, int y, int w, int h, int radius, uint32_t fill, uint32_t border);
void gfx_pill(Canvas *canvas, int x, int y, int w, int h, uint32_t color);
void gfx_dot(Canvas *canvas, int x, int y, int size, uint32_t color);
