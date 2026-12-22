// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_redact.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define ID_LEN       8    // BL_LINK_ID_LEN
#define CUT_AT_END   4    // the start of a value that ends the text: hidden from this length
#define CUT_ANYWHERE 40   // under the shortest cut a line makes in an address (%.64s, or %.60s of an error)

// ASCII only, whatever the locale.
static bool digit(char c) { return c >= '0' && c <= '9'; }
static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
static bool alnum(char c) { return digit(c) || (lower(c) >= 'a' && lower(c) <= 'z'); }
static bool hex(char c) { return digit(c) || (lower(c) >= 'a' && lower(c) <= 'f'); }
static bool host_char(char c) { return alnum(c) || c == '.' || c == '-'; }

// Part of the same word as an address. An id's neighbours are letters and
// digits only: "boreale_<id>_…" is how discovery names it.
static bool joins(BlRedactKind kind, char c)
{
    return alnum(c) || (kind == BlRedact_Broker && (c == '-' || c == '_' || (unsigned char)c >= 0x80));
}

static bool ends_with(const char *text, size_t len, const char *what)
{
    const size_t n = strlen(what);
    if (n > len) return false;
    for (size_t i = 0; i < n; i++)
        if (lower(text[len - n + i]) != what[i]) return false;
    return true;
}

void bl_redact_add(BlRedact *r, BlRedactKind kind, const char *value)
{
    if (!value || !*value) return;
    size_t at = 0;
    while (at < r->count && (r->words[at].kind != kind || strcmp(r->words[at].value, value))) at++;
    if (at == r->count && r->count == BL_REDACT_WORDS) at = 0;   // full: the oldest goes
    if (at < r->count) {
        memmove(&r->words[at], &r->words[at + 1], (r->count - at - 1) * sizeof(r->words[0]));
        r->count--;
    }
    snprintf(r->words[r->count].value, sizeof(r->words[0].value), "%s", value);
    r->words[r->count].kind = kind;
    r->count++;
}

// Each rule looks at text + at, the start of a word, and returns how many
// characters to replace by *mark; 0 when it is not its business.

static size_t given(const BlRedact *r, const char *text, size_t at, const char **mark)
{
    size_t best = 0;
    for (size_t k = 0; k < r->count; k++) {
        const char *value = r->words[k].value, *rest = text + at;
        const BlRedactKind kind = r->words[k].kind;
        if (at && joins(kind, value[0]) && joins(kind, text[at - 1])) continue;
        size_t n = 0;
        while (value[n] && rest[n] && lower(value[n]) == lower(rest[n])) n++;
        const bool whole = !value[n] && !(rest[n] && joins(kind, value[n - 1]) && joins(kind, rest[n]));
        const bool cut = value[n] && (n >= CUT_ANYWHERE || (!rest[n] && n >= CUT_AT_END));
        if ((!whole && !cut) || n <= best) continue;
        best = n;
        *mark = kind == BlRedact_Broker ? "<broker>" : "<id>";
    }
    return best;
}

static size_t topic_id(const char *text, size_t at, const char **mark)
{
    size_t n = 0;
    while (hex(text[at + n])) n++;
    if (n != ID_LEN || alnum(text[at + n])) return 0;
    if (!ends_with(text, at, "boreale/") && !ends_with(text, at, "playguard/") && !ends_with(text, at, "boreale_")) return 0;
    *mark = "<id>";
    return n;
}

static size_t ipv4(const char *text, size_t at, const char **mark)
{
    const char *p = text + at;
    if (at && text[at - 1] == '.') return 0;
    int part[4] = { 0 };
    for (int i = 0; i < 4; i++) {
        if (i && *p++ != '.') return 0;
        int digits = 0;
        for (; digit(*p) && digits < 4; p++, digits++) part[i] = part[i] * 10 + (*p - '0');
        if (!digits || digits > 3 || part[i] > 255) return 0;
    }
    if (alnum(*p) || (*p == '.' && digit(p[1]))) return 0;            // a version
    if (part[0] == 127 || part[0] == 0 || part[0] == 255) return 0;   // nobody's
    const bool lan = part[0] == 10 || (part[0] == 172 && part[1] >= 16 && part[1] < 32) || (part[0] == 192 && part[1] == 168) ||
                     (part[0] == 169 && part[1] == 254);
    *mark = lan ? "<lan-ip>" : "<ip>";
    return (size_t)(p - (text + at));
}

// A MAC address (six pairs) or an IPv6 address (eight groups, or fewer around a "::").
static size_t colons(const char *text, size_t at, const char **mark)
{
    const char *rest = text + at;
    if (at && text[at - 1] == ':') return 0;
    size_t size = 0;
    while (hex(rest[size]) || rest[size] == ':') size++;
    if (alnum(rest[size])) return 0;
    while (size && rest[size - 1] == ':' && !(size > 1 && rest[size - 2] == ':')) size--;
    int count = 0;
    size_t group = 0;
    bool gap = false, pairs = true, groups = true, digits = false;
    for (size_t i = 0; i <= size; i++) {
        if (i < size && rest[i] != ':') {
            digits |= digit(rest[i]);
            group++;
            continue;
        }
        pairs &= group == 2;
        groups &= group <= 4;
        group = 0;
        if (i == size) break;
        count++;
        gap |= i + 1 < size && rest[i + 1] == ':';
    }
    if (pairs && count == 5) *mark = "<mac>";
    else if (count >= 2 && groups && digits && (gap ? count <= 7 : count == 7)) *mark = "<ip>";
    else return 0;
    return size;
}

static size_t lan_host(const char *text, size_t at, const char **mark)
{
    static const char *const SUFFIXES[] = { ".local", ".lan", ".internal", ".localdomain", ".home.arpa", ".fritz.box" };
    size_t size = 0;
    while (host_char(text[at + size])) size++;
    if (text[at + size] == '_') return 0;
    while (size && text[at + size - 1] == '.') size--;
    for (size_t k = 0; k < sizeof(SUFFIXES) / sizeof(SUFFIXES[0]); k++) {
        if (size <= strlen(SUFFIXES[k]) || !ends_with(text + at, size, SUFFIXES[k])) continue;
        *mark = "<lan-host>";
        return size;
    }
    return 0;
}

size_t bl_redact(const BlRedact *r, const char *text, char *out, size_t cap)
{
    if (!cap) return 0;
    size_t len = 0;
    for (size_t at = 0; text[at] && len + 1 < cap;) {
        const char *put = NULL;
        size_t took = given(r, text, at, &put);
        if (!took && alnum(text[at])) {
            took = topic_id(text, at, &put);
            if (!took) took = ipv4(text, at, &put);
            if (!took) took = colons(text, at, &put);
            if (!took) took = lan_host(text, at, &put);
        }
        size_t n = took ? strlen(put) : 0;
        if (!took) {   // the word as it is
            put = text + at;
            while (alnum(put[n])) n++;
            if (!n) n = 1;
            took = n;
        }
        if (n > cap - 1 - len) n = cap - 1 - len;
        memcpy(out + len, put, n);
        len += n;
        at += took;
    }
    out[len] = '\0';
    return len;
}
