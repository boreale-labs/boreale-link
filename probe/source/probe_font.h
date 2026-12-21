// Adapted from Civ-Autoloader (packages/installer/switch2/source/font.h) by Sean,
// MIT License, Copyright (c) 2026 Sean. The licence text is in
// probe/THIRD_PARTY_NOTICES.md. Changes: renamed, split so the drawing runs on
// the host, console-only pieces removed.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
// The vendored stb header is not ours to make warning-free.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wunknown-warning-option"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wcast-qual"
#include "third_party/stb_truetype.h"
#pragma GCC diagnostic pop

typedef struct Canvas Canvas;

typedef struct {
    const unsigned char *data;
    size_t size;
    stbtt_fontinfo info;
    bool ready;
} FontFace;

typedef struct {
    uint64_t key;
    int width;
    int height;
    int xoff;
    int yoff;
    int advance;
    unsigned char *alpha;
} FontGlyph;

typedef struct {
    FontFace faces[6];
    int face_count;
    FontGlyph *glyphs;
    int glyph_count;
    int glyph_capacity;
} Font;

// A face from memory (the shared font of the console, or a file on the host); the
// first one that has a glyph wins. The data must outlive the Font.
bool font_add_face(Font *font, const void *data, size_t size);
void font_set_transform(float scale, int off_x, int off_y);
void font_close(Font *font);
int font_width(Font *font, const char *text, int size);
void font_text_bounds(Font *font, const char *text, int size, int *top, int *height);
bool font_has_glyphs(Font *font, const char *text);
int font_line_height(Font *font, int size);
int font_draw(Font *font, Canvas *canvas, int x, int y, const char *text,
              int size, uint32_t color, int max_width, bool bold);
