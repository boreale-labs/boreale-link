// The parsing half of console_info.h: plain C, shared by PlayGuard, the agent
// and the desktop build, host-tested (tests/console_info).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "console_info.h"

#include <stdio.h>
#include <string.h>

void console_live_init(ConsoleLive *out)
{
    memset(out, 0, sizeof(*out));
    out->battery_pct = -1;
    out->charger = -1;
    out->docked = -1;
    out->temperature_c = -1000;
    out->network = -1;
    out->wifi_bars = -1;
}

ConsoleModel console_model_of(int product_model)
{
    switch (product_model) {
    case 1: return ConsoleModel_Erista;   // Nx
    case 3: return ConsoleModel_Mariko;   // Iowa
    case 4: return ConsoleModel_Lite;     // Hoag
    case 6: return ConsoleModel_Oled;     // Aula
    case 2:                               // Copper
    case 5: return ConsoleModel_Other;    // Calcio
    default: return ConsoleModel_Unknown;
    }
}

const char *console_model_name(ConsoleModel m)
{
    static const char *const NAMES[] = { NULL, "erista", "mariko", "lite", "oled", "other", "switch2" };
    return (unsigned)m < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[m] : NULL;
}

const char *console_region_name(int region)
{
    static const char *const NAMES[] = { "jpn", "usa", "eur", "aus", "htk", "chn" };
    return region >= 0 && (size_t)region < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[region] : NULL;
}

const char *console_charger_name(int charger)
{
    static const char *const NAMES[] = { "none", "official", "low_power", "not_supported" };
    return charger >= 0 && (size_t)charger < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[charger] : NULL;
}

const char *console_network_name(int network)
{
    static const char *const NAMES[] = { "none", "wifi", "ethernet" };
    return network >= 0 && (size_t)network < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[network] : NULL;
}

void console_ip_text(uint32_t addr, char out[16])
{
    const uint8_t *b = (const uint8_t *)&addr;
    snprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

bool console_hekate_version(const uint8_t *bytes, size_t len, char out[16])
{
    const size_t limit = len < 1024 ? len : 1024;
    for (size_t i = 0; i + 7 <= limit; i++) {
        if (memcmp(bytes + i, "ICTC", 4) != 0) continue;
        int v[3];
        bool ok = true;
        for (int k = 0; k < 3; k++) {
            v[k] = bytes[i + 4 + k] - '0';
            ok = ok && v[k] >= 0 && v[k] <= 40;
        }
        if (!ok) continue;
        snprintf(out, 16, "%d.%d.%d", v[0], v[1], v[2]);
        return true;
    }
    return false;
}

static size_t read_head(const char *path, uint8_t *buf, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

// `sd_root` and `rest` joined with one '/'.
static void join(char *out, size_t cap, const char *sd_root, const char *rest)
{
    const size_t n = strlen(sd_root);
    snprintf(out, cap, "%s%s%s", sd_root, n && sd_root[n - 1] == '/' ? "" : "/", rest);
}

bool console_hekate(const char *sd_root, char out[16])
{
    char path[256];
    join(path, sizeof(path), sd_root, "bootloader/update.bin");
    uint8_t head[1024];
    const size_t n = read_head(path, head, sizeof(head));
    return n && console_hekate_version(head, n, out);
}

bool console_kaihen_version(const char *json, size_t len, char out[32])
{
    static const char KEY[] = "\"version\"";
    const size_t k = sizeof(KEY) - 1;
    out[0] = '\0';
    for (size_t i = 0; i + k <= len; i++) {
        if (memcmp(json + i, KEY, k) != 0) continue;
        size_t at = i + k;
        while (at < len && (json[at] == ' ' || json[at] == ':')) at++;
        if (at >= len || json[at++] != '"') return false;
        size_t n = 0;
        while (at + n < len && json[at + n] != '"') {
            const unsigned char c = (unsigned char)json[at + n];
            if (c < 0x20 || c > 0x7E || c == '\\' || n >= 31) return false;
            n++;
        }
        if (!n || at + n >= len) return false;
        memcpy(out, json + at, n);
        out[n] = '\0';
        return true;
    }
    return false;
}

bool console_kaihen(const char *sd_root, char out[32])
{
    char path[256];
    join(path, sizeof(path), sd_root, "kaihen/system.json");
    uint8_t head[1024];
    const size_t n = read_head(path, head, sizeof(head));
    return console_kaihen_version((const char *)head, n, out);
}

// Releases only one of them published, read on 2026-12-28: SeanHeuc/kaihen and
// ouncebrew/kaihen. Both released 20261127.1, 20261128.1 and 20261201.1: not
// listed. okaihen publishes no numbered release (its builds say "dev").
static const struct {
    const char *version, *fork;
} KAIHEN_RELEASES[] = {
    { "20261127", "ouncebrew" },   { "20261128", "ouncebrew" },   { "20261201", "ouncebrew" },
    { "20261130.1", "sean" },      { "20261201.2", "sean" },      { "20261202.1", "sean" },
    { "20261208.1", "sean" },      { "20261219.1", "sean" },
};

// The major number of a release numbered X.Y.Z, else -1. The older releases are
// dates ("20261219.1"): compared as numbers they would pass for newer.
static int semver_major(const char *version)
{
    int major = 0, part = 0, digits = 0;
    for (const char *c = version; c && *c; c++) {
        if (*c >= '0' && *c <= '9') {
            if (++digits > 4) return -1;
            if (part == 0) major = major * 10 + (*c - '0');
        } else if (*c == '.' && digits && part < 2) {
            part++;
            digits = 0;
        } else return -1;
    }
    return part == 2 && digits ? major : -1;
}

static bool dated(const char *version)
{
    size_t n = 0;
    while (version && version[n] >= '0' && version[n] <= '9') n++;
    return n == 8 && (!version[n] || version[n] == '.');
}

ConsoleKaihen console_kaihen_support(uint32_t hen_protocol, const char *version)
{
    if (hen_protocol >= CONSOLE_KAIHEN_MIN_PROTOCOL) return ConsoleKaihen_Ok;
    const int major = semver_major(version);
    if (hen_protocol) return major >= 1 ? ConsoleKaihen_Restart : ConsoleKaihen_Old;
    return dated(version) || major == 0 ? ConsoleKaihen_Old : ConsoleKaihen_Unknown;
}

const char *console_kaihen_fork(bool okaihen_answers, const char *version)
{
    if (okaihen_answers) return "okaihen";
    if (semver_major(version) >= 1) return "ouncebrew";
    for (size_t i = 0; version && i < sizeof(KAIHEN_RELEASES) / sizeof(KAIHEN_RELEASES[0]); i++)
        if (!strcmp(version, KAIHEN_RELEASES[i].version)) return KAIHEN_RELEASES[i].fork;
    return "unknown";
}
