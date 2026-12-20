// Adapted from Civ-Autoloader (packages/installer/switch2/source/ui.c) by Sean,
// MIT License, Copyright (c) 2026 Sean. The licence text is in
// probe/THIRD_PARTY_NOTICES.md. Changes: renamed, the drawing primitives only
// (canvas, blend, rounded rectangles, cards), a transform set from outside.
#include "probe_gfx.h"
#include "probe_font.h"

#include <math.h>

static float g_scale = 1.0f;
static int g_off_x = 0;
static int g_off_y = 0;

static int sx(int value) { return g_off_x + (int)lroundf((float)value * g_scale); }
static int sy(int value) { return g_off_y + (int)lroundf((float)value * g_scale); }

static uint32_t lerp_color(uint32_t a, uint32_t b, int t) {
    const int inv = 255 - t;
    const int r = ((int)(a & 255) * inv + (int)(b & 255) * t) / 255;
    const int g = ((int)((a >> 8) & 255) * inv + (int)((b >> 8) & 255) * t) / 255;
    const int bl = ((int)((a >> 16) & 255) * inv + (int)((b >> 16) & 255) * t) / 255;
    return rgba(r, g, bl, 255);
}

void gfx_fill_gradient(Canvas *canvas, uint32_t top, uint32_t bottom) {
    for (int y = 0; y < canvas->height; ++y) {
        const int t = canvas->height > 1 ? y * 255 / (canvas->height - 1) : 0;
        const uint32_t color = lerp_color(top, bottom, t);
        for (int x = 0; x < canvas->width; ++x)
            canvas->pixels[y * canvas->stride + x] = color;
    }
}

static uint32_t blend_color(uint32_t dst, uint32_t color, unsigned alpha) {
    const unsigned inv = 255 - alpha;
    const unsigned r = (((color >> 0) & 255) * alpha + ((dst >> 0) & 255) * inv) / 255;
    const unsigned g = (((color >> 8) & 255) * alpha + ((dst >> 8) & 255) * inv) / 255;
    const unsigned b = (((color >> 16) & 255) * alpha + ((dst >> 16) & 255) * inv) / 255;
    return 0xff000000U | (b << 16) | (g << 8) | r;
}

static void blend_px(Canvas *canvas, int x, int y, uint32_t color, unsigned alpha) {
    if (x < 0 || x >= canvas->width || y < 0 || y >= canvas->height || !alpha) return;
    uint32_t *dst = &canvas->pixels[y * canvas->stride + x];
    *dst = blend_color(*dst, color, alpha);
}

static void rect_px(Canvas *canvas, int x, int y, int w, int h, uint32_t color) {
    const int left = x < 0 ? 0 : x;
    const int right = x + w > canvas->width ? canvas->width : x + w;
    const int top = y < 0 ? 0 : y;
    const int bottom = y + h > canvas->height ? canvas->height : y + h;
    if (right <= left) return;
    for (int row = top; row < bottom; ++row) {
        uint32_t *line = &canvas->pixels[row * canvas->stride];
        for (int col = left; col < right; ++col)
            line[col] = color;
    }
}

static void round_rect_px(Canvas *canvas, int x, int y, int w, int h,
                          int radius, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;
    if (radius <= 0) {
        rect_px(canvas, x, y, w, h, color);
        return;
    }

    const int left = x < 0 ? 0 : x;
    const int right = x + w > canvas->width ? canvas->width : x + w;
    const int top = y < 0 ? 0 : y;
    const int bottom = y + h > canvas->height ? canvas->height : y + h;
    const float hw = (float)w * 0.5f;
    const float hh = (float)h * 0.5f;
    const float r = (float)radius;
    const float cx = (float)x + hw;
    const float cy = (float)y + hh;
    const bool has_middle = h > radius * 2;
    if (has_middle)
        rect_px(canvas, x, y + radius, w, h - radius * 2, color);

    for (int py = top; py < bottom; ++py) {
        if (has_middle && py >= y + radius && py < y + h - radius) continue;
        const float qy = fabsf(((float)py + 0.5f) - cy) - (hh - r);
        for (int px = left; px < right; ++px) {
            const float qx = fabsf(((float)px + 0.5f) - cx) - (hw - r);
            float sd;
            if (qx <= 0.0f && qy <= 0.0f) {
                sd = (qx > qy ? qx : qy) - r;
            } else {
                const float ax = qx > 0.0f ? qx : 0.0f;
                const float ay = qy > 0.0f ? qy : 0.0f;
                const float outside = sqrtf(ax * ax + ay * ay);
                const float inside = fminf(qx > qy ? qx : qy, 0.0f);
                sd = outside + inside - r;
            }
            const float coverage = 0.5f - sd;
            if (coverage <= 0.0f) continue;
            if (coverage >= 1.0f)
                canvas->pixels[py * canvas->stride + px] = color;
            else
                blend_px(canvas, px, py, color, (unsigned)(coverage * 255.0f));
        }
    }
}

void gfx_rect(Canvas *canvas, int x, int y, int w, int h, uint32_t color) {
    const int px = sx(x);
    const int py = sy(y);
    rect_px(canvas, px, py, sx(x + w) - px, sy(y + h) - py, color);
}

void gfx_round_rect(Canvas *canvas, int x, int y, int w, int h,
                       int radius, uint32_t color) {
    const int px = sx(x);
    const int py = sy(y);
    const int pr = (int)lroundf((float)radius * g_scale);
    round_rect_px(canvas, px, py, sx(x + w) - px, sy(y + h) - py, pr, color);
}

void gfx_card(Canvas *canvas, int x, int y, int w, int h,
                 int radius, uint32_t fill, uint32_t border) {
    gfx_round_rect(canvas, x, y, w, h, radius, border);
    gfx_round_rect(canvas, x + 1, y + 1, w - 2, h - 2, radius - 1, fill);
}

void gfx_pill(Canvas *canvas, int x, int y, int w, int h, uint32_t color) {
    gfx_round_rect(canvas, x, y, w, h, h / 2, color);
}

void gfx_dot(Canvas *canvas, int x, int y, int size, uint32_t color) {
    gfx_round_rect(canvas, x, y, size, size, size / 2, color);
}

void gfx_set_transform(float scale, int off_x, int off_y)
{
    g_scale = scale > 0.0f ? scale : 1.0f;
    g_off_x = off_x;
    g_off_y = off_y;
    font_set_transform(g_scale, off_x, off_y);
}

int gfx_scaled(int value)
{
    return (int)lroundf((float)value * g_scale);
}
