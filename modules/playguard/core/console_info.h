// console_info — what else the console says about itself, for the remote
// link's system document (sync/sync_system.h): its model, name and region,
// its power and network, how long it has been on, the space left, hekate on
// the SD card, and the serial number PRODINFO holds. Each value is "unknown"
// (-1, "", ConsoleModel_Unknown) when its call fails: nothing is guessed.
// The readers are console_info.c (libnx, PlayGuard and the agent) and
// sim/sim_console.c (the desktop build); the parsing below is plain C
// (console_info_pure.c, host-tested in tests/console_info).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_awake.h"
#include "core/sysinfo.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ConsoleModel_Unknown = 0,
    ConsoleModel_Erista,   // the first Switch (Nx)
    ConsoleModel_Mariko,   // the 2019 revision (Iowa)
    ConsoleModel_Lite,     // Switch Lite (Hoag)
    ConsoleModel_Oled,     // Switch OLED (Aula)
    ConsoleModel_Other,    // a development model (Copper, Calcio)
    ConsoleModel_Switch2,  // told by the platform (kit's core/sys_platform.h): libnx lists no product model for it
} ConsoleModel;

// What changes while it runs: read at each state document.
typedef struct {
    ConsoleModel model;
    char         nickname[0x80];   // System Settings › System › Console nickname
    char         region[4];        // "jpn", "usa", "eur", "aus", "htk" (Hong Kong, Taiwan, Korea), "chn"
    int          battery_pct;      // 0–100
    int          charger;          // 0 none, 1 enough power (the official charger, the dock), 2 low power, 3 not supported
    int          docked;           // 1 docked (boost performance mode), 0 handheld
    int          temperature_c;    // the internal sensor, whole degrees; -1000 unknown
    int          network;          // 0 none, 1 Wi-Fi, 2 ethernet
    char         ip[16];           // "192.168.1.20"
    int          wifi_bars;        // 0–3, Wi-Fi only
    char         ssid[33];
    uint64_t     uptime_s;         // since the console started (not since it woke up); 0 unknown
    char         kaihen[32];       // Switch 2: kaiHEN's release on the SD card ("20261219.1"); "" unknown or elsewhere
    char         kaihen_fork[12];  // Switch 2: whose kaiHEN ("sean", "okaihen", "ouncebrew", "unknown")
    uint8_t      kaihen_support;   // Switch 2: a ConsoleKaihen; unknown elsewhere
} ConsoleLive;

// The oldest kaiHEN the Boréale homebrews support, and the protocol its HEN
// speaks (HEN_PROTOCOL_VERSION): no earlier release, of any fork, says more
// than 14. A homebrew under an older one asks for the update; it still runs.
#define CONSOLE_KAIHEN_MIN          "1.0.0"
#define CONSOLE_KAIHEN_MIN_PROTOCOL 15

typedef enum {
    ConsoleKaihen_Unknown = 0,   // not a Switch 2, or nothing said which
    ConsoleKaihen_Ok,            // CONSOLE_KAIHEN_MIN or later is running
    ConsoleKaihen_Old,           // an older one: ask for the update
    ConsoleKaihen_Restart,       // the card is up to date, the running HEN is not: restart the console
} ConsoleKaihen;

// Space on a storage, in MiB; -1 unknown.
typedef struct {
    int64_t free_mb, total_mb;
} ConsoleSpace;

void console_live_init(ConsoleLive *out);   // every field unknown
void console_live_read(ConsoleLive *out);
// Only what changes while the console runs (power, dock, temperature,
// network, uptime): the model, the nickname and the region of `out` are kept,
// so a caller reads those once with console_live_read() and then refreshes.
void console_live_read_dynamic(ConsoleLive *out);
// A read of a service that took `ms` or more (what: "psm (battery, charger)"),
// told when the call returns; set by the agent for its log. libnx readers only.
typedef void (*console_slow_fn)(const char *what, uint32_t ms);
void console_info_watch(console_slow_fn fn, uint32_t slow_ms);
// The ledger of the time slept through: a read's duration, what it reports
// and what the watchdog sees, leaves it out. NULL: the raw clock. libnx
// readers only.
void console_info_awake(const BlAwake *awake);
// The read under way and for how long (NULL when none): for a watchdog on
// another thread, to name the service a call is stuck in. libnx readers only.
const char *console_read_stage(uint64_t *since_ms);
// The console nickname alone (System Settings), "" unknown: the console's
// name in Home Assistant when sync.conf names none.
void console_nickname_read(char out[0x80]);
// The SD card's, and the NAND's user partition (the system in use: the
// emuMMC's on an emuMMC).
void console_space_read(ConsoleSpace *sd, ConsoleSpace *nand);

// Whether this is a Switch 2: its model as the reader told it, or kaiHEN's
// marker with no Atmosphère (known before the first console read). Either may
// be NULL.
static inline bool console_is_switch2(const SysInfo *sys, const ConsoleLive *live)
{
    return (live && live->model == ConsoleModel_Switch2) || (sys && !sys->is_atmosphere && sys->kaihen_marker);
}

// ---- parsing (console_info_pure.c) ----

ConsoleModel console_model_of(int product_model);   // SetSysProductModel
const char  *console_model_name(ConsoleModel m);    // "erista" …; NULL unknown
const char  *console_region_name(int region);       // SetRegion; NULL unknown
const char  *console_charger_name(int charger);     // "none", "official", "low_power", "not_supported"; NULL unknown
const char  *console_network_name(int network);     // "none", "wifi", "ethernet"; NULL unknown
// The IPv4 address nifm gives (network byte order in memory) as text.
void         console_ip_text(uint32_t addr, char out[16]);

// hekate's version in bootloader/update.bin: the "ICTC" magic of its
// ipl_ver, then one byte per number ('0' + n), within the first kilobyte.
bool console_hekate_version(const uint8_t *bytes, size_t len, char out[16]);
// The same from `sd_root`/bootloader/update.bin.
bool console_hekate(const char *sd_root, char out[16]);
// kaiHEN's release from its `system.json`: the top-level "version", which the
// release writes first, before the libraries' own. False: none, or too long.
bool console_kaihen_version(const char *json, size_t len, char out[32]);
// The same from `sd_root`/kaihen/system.json.
bool console_kaihen(const char *sd_root, char out[32]);

// Whose kaiHEN runs: "okaihen" when its HEN answered a command only it has,
// else "ouncebrew" for a release numbered X.Y.Z (the original since 1.0.0),
// else the fork that alone published this dated release, else "unknown": a
// date two of them used, or one not listed, names nobody.
const char *console_kaihen_fork(bool okaihen_answers, const char *version);
// Whether the kaiHEN is one the homebrews support. `hen_protocol` is the
// running HEN's (0: not asked or no answer) and decides; `version` is the
// card's release, which alone only tells an old one.
ConsoleKaihen console_kaihen_support(uint32_t hen_protocol, const char *version);

// The kaiHEN of this console and nothing else (libnx, console_info.c): the
// card's release ("" unreadable) and whose it is. false, both empty, on
// anything but a Switch 2. What console_live_read puts in ConsoleLive, for a
// homebrew that does not want the rest of that read.
bool console_kaihen_read(char version[32], char fork[12]);
// console_kaihen_support of this console's running HEN and card (libnx,
// console_info.c). Unknown on anything but a Switch 2.
ConsoleKaihen console_kaihen_support_read(void);

#ifdef __cplusplus
}
#endif
