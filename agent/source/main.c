// boreale-link — keeps the console's remote link (MQTT, Home Assistant) up
// while PlayGuard is closed: the same session engine as the app
// (source/sync/sync_engine.c), the console read and changed through the same
// service layer (source/core/), orders carried out through the same gate,
// unlock and relock (source/sync/sync_exec.c), and only under the "auto"
// policy; with "ask" they wait for PlayGuard.
//
// While PlayGuard runs it holds a pg:agent session (agent_ipc.c): the agent
// stays the only MQTT client, publishes what PlayGuard pushes, and hands it
// the orders; in the foreground PlayGuard is the only one to read pctl.
//
// Files (sd:/config/boreale/playguard/, as PlayGuard's; agent_home.h): sync.conf (the settings,
// PlayGuard's Remote access screen) and sync/profiles.txt, shared by every
// system on the SD card; in this system's own folder, nand/<system>/sync/
// (core/nand_key.h): nro_state.txt (what PlayGuard last saved: records,
// read-only) and names.txt, and, written here, agent_state.txt (the records of
// what the agent changed) and agent_events.log (its orders, imported into
// PlayGuard's history); one folder up, homebrew_owners.json (which account
// plays each homebrew, read only), group.json and group_history.json (the
// linked consoles and how far back their play time is taken, read only but to
// settle the list) and activity/<year>.json (PlayGuard's dated history, read
// to answer a linked console); written here, sync/peers/<console>/ (what a
// linked console gave of its play time); logs/reports/report_*.txt (reports
// asked for, named and pruned as PlayGuard's).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <switch.h>

#include "agent_core.h"
#include "agent_home.h"
#include "agent_outbox.h"
#include "sealed_box.h"
#include "agent_host.h"
#include "agent_relay.h"
#include "bl_agent_conf.h"
#include "bl_awake.h"
#include "bl_pulse.h"
#include "bl_log.h"
#include "bl_redact.h"
#include "bl_app.h"
#include "bl_cache.h"
#include "bl_console_id.h"
#include "bl_http.h"
#include "bl_latest.h"
#include "bl_ntp.h"
#include "bl_relay.h"
#include "bl_net.h"
#include "bl_trace.h"
#include "bl_tls.h"
#include "core/calendar.h"
#include "console_info.h"
#include "nand_key.h"
#include "pctl_ops.h"
#include "playstats.h"
#include "sync_engine.h"
#include "sync_icons.h"
#include "sync_state.h"
#include "sync_system.h"
#include "sync_notices.h"
#include "sync_owners.h"
#include "sync_rules.h"
#include "sync_group.h"
#include "sync_group_activity.h"
#include "sync_people.h"
#include "sync_common.h"
#include "sync_seen.h"
#include "sync_titles.h"
#include "sync_watch.h"
#include "agent_cards.h"
#include "sync_cards.h"
#include "core/sysinfo.h"
#include "time_ops.h"
#include "core/write_guard.h"

#ifndef AGENT_VERSION
#define AGENT_VERSION "0.0.0"
#endif
#ifndef AGENT_BUILD
#define AGENT_BUILD ""   // unknown: the documents say null
#endif
// Whose numbers AGENT_VERSION follows and which kind of build it is (agent/Makefile).
#ifndef AGENT_SOURCE
#define AGENT_SOURCE ""   // unknown: null too
#endif
#ifndef AGENT_CHANNEL
#define AGENT_CHANNEL ""
#endif

#define DATA_DIR     "sdmc:/" AGENT_HOME_DIR
#define CONF_PATH    DATA_DIR "/sync.conf"
#define LINK_PATH    "sdmc:/" BL_LINK_CONF_FILE   // the broker's settings, every Boréale homebrew's
#define SYNC_DIR     DATA_DIR "/sync"
#define PROFILES     SYNC_DIR "/profiles.txt"
#define REPORTS_DIR  DATA_DIR "/logs/reports"
#define ICON_CACHE   "sdmc:/" BL_CACHE_ICONS_DIR   // the homebrews' shared icons (bl_cache), read only

// This system's (nand/<key>/sync/), once the system is known (system_paths()).
static char g_system_dir[64];
static char NRO_STATE[96], AGENT_STATE[96], AGENT_BEDTIME[96], AGENT_EVENTS[96], NAMES[96], INTEGRATION[96], AGENT_WATCHDOG[96];
static char ICONS[96], AGENT_ICONS[96], TITLES[96];
static char OWNERS_JSON[96];   // which account plays each homebrew: PlayGuard's, read only
static char RULES_JSON[96], RULES_STATE[96], WEEK_LEDGER[96], APP_SEEN[96], ORDERS_DONE[96];
static char TIME_REQUEST[sizeof(ORDERS_DONE) + 8];
static char TIME_STATE[96];   // the play-time settings the linked consoles keep the same: the agent's record
static char COMMON_JSON[96], COMMON_STATE[96];   // the time the linked consoles share: the agent's document for PlayGuard, and its record
static char GROUP_JSON[96], GROUP_VIEW[96];   // the linked consoles: PlayGuard's list, and the agent's view for it
static char PEOPLE_JSON[96];   // who plays on the linked consoles
static char GROUP_HISTORY[96], PEERS_DIR[96], ACTIVITY_DIR[96];   // their play time: PlayGuard's choice, what they gave, and this console's own history
static bool g_emummc;
// PlayGuard's folder is at its place (agent_home.h): until then none of its files is read or written.
static volatile bool g_home_ready;

#define ACTIVITY_EVERY_MS (5 * 60 * 1000ULL)
#define CONF_CHECK_MS     (30 * 1000ULL)

// Where the loop is, and when it last turned (the system tick): what the
// watchdog says when a call never returns (seen on a console, the link then
// showed its last status for hours). Each part that calls a service names
// itself, and puts back the part it was called from.
static const char PHASE_LINK[] = "the link (network)";
static const char PHASE_HANDOVER[] = "the hand-over (network)";
static const char PHASE_ICON[] = "the game's icon (SD card, network)";
static const char *volatile g_phase = "start-up";
static volatile uint64_t g_turn_ms;
// The link as the loop last saw it, for the life marks (the engine is the loop's alone).
static volatile bool g_link_up;

static const char *phase(const char *p)
{
    const char *was = g_phase;
    g_phase = p;
    return was;
}

// The wall clock read once a turn: a line logged, the watchdog's too, starts
// with its local time without calling the time service (it may be the call
// that hangs).
static volatile u64 g_wall_posix, g_wall_ms;
static volatile s32 g_wall_offset;   // local time minus UTC, in seconds

static void wall_read(uint64_t now_ms)
{
    u64 posix = 0;
    LocalTime t;
    if (!time_local_now(&posix, &t)) return;
    g_wall_offset = agent_utc_offset(calendar_days_from_civil(t.year, t.month, t.day), t.hour * 3600u + t.minute * 60u + t.second, posix);
    g_wall_ms = now_ms;
    g_wall_posix = posix;
}

// The local date and time from it, "YYYY-MM-DD HH:MM:SS"; false while unknown.
static bool wall_stamp(char out[32])
{
    const u64 wall = g_wall_posix;
    if (!wall) return false;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    const s64 local = (s64)(wall + (now > read ? (now - read) / 1000 : 0)) + g_wall_offset;
    const s64 days = local >= 0 ? local / 86400 : (local - 86399) / 86400;
    const unsigned s = (unsigned)(local - days * 86400);
    int y = 0;
    unsigned m = 0, d = 0;
    calendar_civil_from_days(days, &y, &m, &d);
    snprintf(out, 32, "%04d-%02u-%02u %02u:%02u:%02u", y, m, d, s / 3600, s / 60 % 60, s % 60);
    return true;
}

// A sysmodule: no applet, one fs session, a heap of its own.
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

#ifdef __SWITCH2__
// A kaiHEN plugin (host_kaihen.c): the heap libounce allocates for it.
#define INNER_HEAP_SIZE 0x400000
#else
#define INNER_HEAP_SIZE 0x180000
static char g_heap[INNER_HEAP_SIZE];

void __libnx_initheap(void)
{
    extern char *fake_heap_start;
    extern char *fake_heap_end;
    fake_heap_start = g_heap;
    fake_heap_end   = g_heap + INNER_HEAP_SIZE;
}
#endif

static bool s_sd_mounted;

#ifndef __SWITCH2__
void __appInit(void)
{
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    // The firmware version (the service layer gates commands on it), and
    // Atmosphère's mark (bit 31), as hbloader gives an application.
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            u32 v = MAKEHOSVERSION(fw.major, fw.minor, fw.micro);
            if (R_SUCCEEDED(splInitialize())) {
                u64 ams = 0;
                if (R_SUCCEEDED(splGetConfig((SplConfigItem)65000, &ams))) v |= BIT(31);
                splExit();
            }
            hosversionSet(v);
        }
        setsysExit();
    }
    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    s_sd_mounted = R_SUCCEEDED(fsdevMountSdmc());
    timeInitialize();
}

void __appExit(void)
{
    timeExit();
    fsdevUnmountAll();
    fsExit();
    smExit();
}
#endif   // the plugin starts its services itself (host_kaihen.c)

// ---- shared with the IPC thread (agent_ipc.c) ----

AgentShared g_shared;
AgentRelay  g_relay;     // the bl:link sessions, under g_lock as well
Mutex       g_lock;
void        agent_ipc_start(void);

// ---- the journal ----
// One line per record, "HH:MM:SS.mmm L module text" (bl_log.h), into the ring
// PlayGuard reads and into agent.log on the card, written in groups by the loop
// (log_flush) and rotated by size. The level (agent.conf's log_level) is read
// before a line is formatted (ALOG, agent_core.h); the file's limits are the
// same file's log_max_kb and log_keep_files, read again when it changes.
// The broker's address and the console's ids never enter it, at any level: each
// line, the library's too, goes through bl_redact (agent_logf) before it is kept.
volatile int g_log_level = BL_LOG_INFO;
static volatile uint32_t g_log_max_kb = BL_LOG_KB_DEFAULT, g_log_keep = BL_LOG_KEEP_DEFAULT;
static volatile bool g_pulse_on = true;   // agent.conf's pulse
#define AGENT_LOG_PATH   "sdmc:/" BL_AGENT_LOG_FILE
#define AGENT_CONF_PATH  "sdmc:/" BL_AGENT_CONF_FILE
#define LOG_BUF_SIZE     8192
#define LOG_FLUSH_MS     3000ULL
static char     g_log_store[LOG_BUF_SIZE];
static BlLogBuf g_log_buf;   // under g_lock
static BlRedact g_redact;    // under g_lock
static uint64_t g_log_flushed_at;

// The local time of day from the wall clock read once a turn, to the
// millisecond (the time since that reading is the system tick's).
static bool wall_clock(unsigned *h, unsigned *m, unsigned *s, unsigned *ms)
{
    const u64 wall = g_wall_posix;
    if (!wall) return false;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    s64 day_ms = (((s64)wall + g_wall_offset) * 1000 + (s64)(now > read ? now - read : 0)) % 86400000;
    if (day_ms < 0) day_ms += 86400000;
    *h = (unsigned)(day_ms / 3600000);
    *m = (unsigned)(day_ms / 60000 % 60);
    *s = (unsigned)(day_ms / 1000 % 60);
    *ms = (unsigned)(day_ms % 1000);
    return true;
}

void agent_logf(BlLogLevel level, const char *module, const char *fmt, ...)
{
    char text[BL_LOG_LINE_MAX - 32], clean[BL_LOG_LINE_MAX], line[BL_LOG_LINE_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    unsigned h = 0, m = 0, s = 0, ms = 0;
    const bool known = wall_clock(&h, &m, &s, &ms);
    mutexLock(&g_lock);
    bl_redact(&g_redact, text, clean, sizeof(clean));
    bl_log_format(line, sizeof(line), known, h, m, s, ms, level, module, clean);
    agent_log(&g_shared, line);
    bl_logbuf_add(&g_log_buf, line);
    mutexUnlock(&g_lock);
}

// The library's lines (net, tls, mqtt, link, http, ntp: bl_trace.h) come here,
// into the same journal and under the same level.
static void trace_sink(BlLogLevel level, const char *module, const char *text)
{
    agent_logf(level, module, "%s", text);
}

// What the journal hides from now on: before the first line that could say it.
static void log_hide(BlRedactKind kind, const char *value)
{
    mutexLock(&g_lock);
    bl_redact_add(&g_redact, kind, value);
    mutexUnlock(&g_lock);
}

// An id and, on emuMMC, the one it gives that system's device.
static void log_hide_id(const char *id)
{
    char device[SYNC_ID_LEN + 1];
    sync_conf_id_to_device(id, g_emummc, device);
    log_hide(BlRedact_Id, id);
    log_hide(BlRedact_Id, device);
}

// The lines waiting go to the card: at most every LOG_FLUSH_MS, or at once
// when the buffer is over half full. From the loop only (the card may be slow:
// the watchdog names the phase).
static void log_flush(uint64_t now)
{
    static char out[LOG_BUF_SIZE + 128];
    mutexLock(&g_lock);
    const size_t pending = g_log_buf.len;
    mutexUnlock(&g_lock);
    if (!pending || (now - g_log_flushed_at < LOG_FLUSH_MS && pending < LOG_BUF_SIZE / 2)) return;
    g_log_flushed_at = now;
    mutexLock(&g_lock);
    const size_t n = bl_logbuf_take(&g_log_buf, out, sizeof(out));
    mutexUnlock(&g_lock);
    if (n) bl_log_append(AGENT_LOG_PATH, g_log_max_kb, g_log_keep, out, n);
}

// agent.conf's level and rotation, applied: the checks thread reads the file
// when its date changes, and once at start (before the first line).
static bool g_notify;   // agent.conf's notify: cards on the screen (agent_cards.h)
static bool g_cards_reading;   // a reading for the cards alone: no event of the broker to tell

static void log_conf_apply(const BlAgentConf *c)
{
    __atomic_store_n(&g_notify, c->notify, __ATOMIC_RELAXED);
    const int was = g_log_level;
    g_log_level = (int)c->log_level;
    bl_trace_level_set(c->log_level);
    g_log_max_kb = c->log_max_kb;
    g_log_keep = c->log_keep_files;
    if (g_pulse_on != c->pulse) {
        g_pulse_on = c->pulse;
        agent_logf(BL_LOG_INFO, "pulse", "life marks %s (agent.conf)", c->pulse ? "on" : "off");
    }
    if (was != (int)c->log_level)
        agent_logf(BL_LOG_INFO, "log", "level %s, file %u KB x %u", bl_log_level_name(c->log_level),
                   (unsigned)c->log_max_kb, (unsigned)c->log_keep_files);
}

// ---- files ----

static size_t read_file(const char *path, char *out, size_t cap)
{
    const uint64_t t0 = bl_now_ms();
    FILE *f = fopen(path, "rb");
    if (!f) {
        // Being replaced (FAT: no rename over a file), or a power cut then: the
        // whole new text is in "<path>.tmp", or by now in the file.
        char tmp[160];
        snprintf(tmp, sizeof(tmp), "%s.tmp", path);
        f = fopen(tmp, "rb");
        if (!f) f = fopen(path, "rb");
    }
    if (!f) {
        ALOG(BL_LOG_VERBOSE, "sd", "read %s: absent (errno %d)", strrchr(path, '/') ? strrchr(path, '/') + 1 : path, errno);
        return 0;
    }
    const size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = '\0';
    ALOG(BL_LOG_VERBOSE, "sd", "read %s: %u B in %u ms", strrchr(path, '/') ? strrchr(path, '/') + 1 : path, (unsigned)n,
         (unsigned)(bl_now_ms() - t0));
    return n;
}

// A file opened for writing, created owner-writable only (fopen would ask
// for 0666; the SD card's FAT keeps no modes, but nothing should ask for it).
static FILE *open_write(const char *path, bool append)
{
    const int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    if (fd < 0) return NULL;
    FILE *f = fdopen(fd, append ? "ab" : "wb");
    if (!f) close(fd);
    return f;
}

// Whether a file can be opened for reading. Not stat(): a name that was
// checked and then acted on is a window for another process to swap the file,
// and open() is the one call that both asks and gets a descriptor.
static bool file_present(const char *path)
{
    const int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    close(fd);
    return true;
}

static bool write_file_raw(const char *path, const char *text, size_t len)
{
    // As PlayGuard's paths::atomic_write (sync.conf is written by both):
    // "<path>.part", renamed "<path>.tmp" once whole, so a ".tmp" is always
    // a complete file and a write cut short leaves only a ".part".
    char tmp[160], part[160];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    snprintf(part, sizeof(part), "%s.part", path);
    // A write stopped between removing the file and renaming its ".tmp":
    // that ".tmp" is the only good copy, put in place first.
    if (!file_present(path) && file_present(tmp)) rename(tmp, path);
    FILE *f = open_write(part, false);
    if (!f) {
        ALOG(BL_LOG_DEBUG, "sd", "cannot open %s for writing (errno %d)", part, errno);
        return false;
    }
    // On the card before the old file goes: a power loss cannot leave an
    // empty one.
    const bool ok = fwrite(text, 1, len, f) == len && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) != 0 || !ok) {
        ALOG(BL_LOG_DEBUG, "sd", "write of %s cut short (errno %d)", part, errno);
        remove(part);
        return false;
    }
    // An older ".tmp" next to the file goes (FAT: no rename over a file);
    // without the file it is kept, and this write fails rather than lose it.
    if (file_present(path)) remove(tmp);
    if (rename(part, tmp) != 0) {
        ALOG(BL_LOG_DEBUG, "sd", "rename %s to .tmp failed (errno %d)", part, errno);
        remove(part);
        return false;
    }
    remove(path);
    return rename(tmp, path) == 0;
}

static bool write_file(const char *path, const char *text, size_t len)
{
    const uint64_t t0 = bl_now_ms();
    const bool ok = write_file_raw(path, text, len);
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    if (ok) ALOG(BL_LOG_DEBUG, "sd", "wrote %s: %u B in %u ms", name, (unsigned)len, (unsigned)(bl_now_ms() - t0));
    else ALOG(BL_LOG_ERROR, "sd", "cannot write %s (%u B, errno %d, %u ms)", name, (unsigned)len, errno, (unsigned)(bl_now_ms() - t0));
    return ok;
}

static uint64_t mtime_of(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (uint64_t)st.st_mtime : 0;
}

static bool exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

// The SD card at boot may come a moment after the agent: retried for about
// 10 s (as the recovery sysmodule does), then again by the main loop.
static bool wait_for_sd(int tries)
{
    for (int i = 0; i < tries && !s_sd_mounted; i++) {
        svcSleepThread(250000000ULL);
        const Result rc = fsdevMountSdmc();
        s_sd_mounted = R_SUCCEEDED(rc);
        if (s_sd_mounted) ALOG(BL_LOG_INFO, "sd", "card mounted after %d try(ies)", i + 1);
        else ALOG(BL_LOG_VERBOSE, "sd", "mount try %d/%d failed: 0x%x", i + 1, tries, (unsigned)rc);
    }
    if (!s_sd_mounted) ALOG(BL_LOG_WARN, "sd", "card not mounted after %d try(ies)", tries);
    return s_sd_mounted;
}

// The folders, each level in turn (mkdir makes one).
static void make_dirs(void)
{
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/boreale", 0777);   // agent.conf, latest.conf, agent.log
    if (!g_home_ready) return;
    mkdir(DATA_DIR, 0777);
    mkdir(SYNC_DIR, 0777);
    mkdir(DATA_DIR "/nand", 0777);
    mkdir(g_system_dir, 0777);
    char sync_dir[80];
    snprintf(sync_dir, sizeof(sync_dir), "%s/sync", g_system_dir);
    mkdir(sync_dir, 0777);
}

// This system's folder, named as PlayGuard names it (util/nand.hpp).
static void system_paths(void)
{
    static SysInfo si;
    sysinfo_get(&si);
    const SysStorage storage = sysinfo_storage(&si);
    g_emummc = storage == SysStorage_EmuMMC;
    ALOG(BL_LOG_DEBUG, "agent", "system: %s (storage %d)", g_emummc ? "emuMMC" : "sysMMC", (int)storage);
    snprintf(g_system_dir, sizeof(g_system_dir), DATA_DIR "/nand/%s",
             nand_key_name(storage != SysStorage_Unknown, g_emummc));
    snprintf(NRO_STATE, sizeof(NRO_STATE), "%s/sync/nro_state.txt", g_system_dir);
    snprintf(AGENT_STATE, sizeof(AGENT_STATE), "%s/sync/agent_state.txt", g_system_dir);
    snprintf(AGENT_BEDTIME, sizeof(AGENT_BEDTIME), "%s/sync/bedtime_off.txt", g_system_dir);
    snprintf(AGENT_EVENTS, sizeof(AGENT_EVENTS), "%s/sync/agent_events.log", g_system_dir);
    snprintf(NAMES, sizeof(NAMES), "%s/sync/names.txt", g_system_dir);
    snprintf(INTEGRATION, sizeof(INTEGRATION), "%s/sync/integration.json", g_system_dir);
    snprintf(AGENT_WATCHDOG, sizeof(AGENT_WATCHDOG), "%s/sync/agent_watchdog.log", g_system_dir);
    snprintf(ICONS, sizeof(ICONS), "%s/sync/icons.txt", g_system_dir);
    snprintf(AGENT_ICONS, sizeof(AGENT_ICONS), "%s/sync/agent_icons.txt", g_system_dir);
    snprintf(TITLES, sizeof(TITLES), "%s/sync/titles.txt", g_system_dir);
    snprintf(OWNERS_JSON, sizeof(OWNERS_JSON), "%s/homebrew_owners.json", g_system_dir);
    snprintf(RULES_JSON, sizeof(RULES_JSON), "%s/rules.json", g_system_dir);
    snprintf(RULES_STATE, sizeof(RULES_STATE), "%s/sync/rules_state.txt", g_system_dir);
    snprintf(GROUP_JSON, sizeof(GROUP_JSON), "%s/group.json", g_system_dir);
    snprintf(PEOPLE_JSON, sizeof(PEOPLE_JSON), "%s/people.json", g_system_dir);
    snprintf(GROUP_VIEW, sizeof(GROUP_VIEW), "%s/sync/group_view.json", g_system_dir);
    snprintf(GROUP_HISTORY, sizeof(GROUP_HISTORY), "%s/group_history.json", g_system_dir);
    snprintf(PEERS_DIR, sizeof(PEERS_DIR), "%s/sync/peers", g_system_dir);
    snprintf(ACTIVITY_DIR, sizeof(ACTIVITY_DIR), "%s/activity", g_system_dir);
    snprintf(COMMON_JSON, sizeof(COMMON_JSON), "%s/sync/common.json", g_system_dir);
    snprintf(COMMON_STATE, sizeof(COMMON_STATE), "%s/sync/common_state.txt", g_system_dir);
    snprintf(TIME_STATE, sizeof(TIME_STATE), "%s/sync/time_state.json", g_system_dir);
    snprintf(WEEK_LEDGER, sizeof(WEEK_LEDGER), "%s/sync/week_ledger.txt", g_system_dir);
    snprintf(APP_SEEN, sizeof(APP_SEEN), "%s/sync/app_seen.txt", g_system_dir);
    snprintf(ORDERS_DONE, sizeof(ORDERS_DONE), "%s/sync/orders_done.txt", g_system_dir);
    snprintf(TIME_REQUEST, sizeof(TIME_REQUEST), "%s/sync/time_request.txt", g_system_dir);
}

// ---- the agent's state ----

static SyncConf      g_conf;
static bool          g_conf_ok;
static uint64_t      g_conf_mtime, g_link_mtime, g_nro_mtime, g_conf_checked;
static BlLinkConf    g_link;
static AgentNroState g_nro;
static SyncRecords   g_records;
static char          g_firmware[16];
static char          g_today[11];
static SyncEngine    g_engine;
static bool          g_engine_on;
static bool          g_engine_made;   // g_engine was initialised: it starts again with the orders it had
// The child's time request (sync_ask.h), in sync/time_request.txt: the
// agent's to keep, the link up or not.
static SyncAsk       g_ask;
static uint32_t      g_ask_saved, g_ask_serial;
static uint8_t       g_ask_refused;
static BlTcp         g_tcp;
static BlTls         g_tls;
static bool          g_sockets;
static bool          g_stopped;   // asked to leave (bl:link's Shutdown): offline until Resume, BL_RELAY_LEAVE_MS or the end of the process

// What the checks thread found (latest.conf), for the system document: written
// there, read by the loop. g_checks_on: agent.conf asks for a check at least,
// so that the document says "checked" or "not yet" instead of saying nothing.
static BlLatest      g_latest;
static bool          g_checks_on;

static char     g_text[0x4000];          // files read
// The local rules (rules_tick, further down); the state tells the pauses.
static SyncRules      g_rules;
static SyncRulesState g_rules_state;
static SyncBreaksState g_breaks;      // the pauses' block in progress (memory only)
static SyncWeekView   g_week_view;    // the weekly budget and the week, as the last reading found them
static bool           g_rules_state_read;
static uint64_t       g_rules_at;
static char           g_rules_last[32];   // the last failure logged, not said again every minute
static char     g_doc[AGENT_DOC_LARGE];  // documents taken from the shared state
static char     g_activity[AGENT_DOC_STATE];
static size_t   g_activity_len;
static uint64_t g_activity_at;
static uint32_t g_activity_s;            // today's total, for the state
static bool     g_activity_ok;
static u64      g_playing, g_playing_since;
static u64      g_waiting;               // none in front: the one suspended in the background
static bool     g_front_ok;              // the last read of what is in front worked
static PlayLogTotal g_totals[PLAYSTATS_MAX];
static size_t   g_n_totals;
static PlayLogAccountDays g_accounts[PLAYSTATS_MAX_ACCOUNTS];
static size_t   g_n_accounts;            // SIZE_MAX: not known
static u8       g_day_wday[7];

// The console's id made from the NAND (bl_console_id.h), once: the author id
// does not change while the console runs. A read that fails is tried again at
// the next load_conf, and said once at Warn.
static uint8_t     g_author[BL_CONSOLE_AUTHOR_SIZE];
static bool        g_author_ok;
static unsigned    g_author_fails;
static BlConsoleId g_cid;

static bool read_author(void)
{
    if (g_author_ok) return true;
    Result rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        Uuid id;
        rc = setsysGetMiiAuthorId(&id);
        setsysExit();
        if (R_SUCCEEDED(rc)) {
            memcpy(g_author, id.uuid, sizeof(g_author));
            memset(&id, 0, sizeof(id));
            g_author_ok = bl_console_author_usable(g_author);
            if (!g_author_ok) ALOG(BL_LOG_WARN, "id", "set:sys gave a blank author id: not used for the console id");
            return g_author_ok;
        }
    }
    g_author_fails++;
    ALOG(g_author_fails == 1 ? BL_LOG_WARN : BL_LOG_DEBUG, "id", "cannot read the author id (set:sys, rc 0x%x, try %u)",
         (unsigned)rc, g_author_fails);
    return false;
}

// g_conf.console_id is link.conf's (what the app drew at random); replace it
// by the NAND's and keep the old one as the former id. link.conf itself is not
// touched: this runs at every start and every reload and gives the same
// answer, told at its level once per start (or when it changes), then in Debug.
static void apply_console_id(void)
{
    static bool told;
    const BlConsoleId last = g_cid;
    const char *stored = g_conf.console_id;
    char before[SYNC_ID_LEN + 1];
    snprintf(before, sizeof(before), "%s", stored);
    const bool author = read_author();
    bl_console_id_resolve(before, author ? g_author : NULL, &g_cid);
    snprintf(g_conf.console_id, sizeof(g_conf.console_id), "%s", g_cid.id);
    snprintf(g_conf.former_console_id, sizeof(g_conf.former_console_id), "%s", g_cid.former);
    log_hide_id(before);
    log_hide_id(g_cid.id);
    ALOG(BL_LOG_VERBOSE, "id", "link.conf says '%s', the NAND says %s, set:sys %s", before, g_cid.source == BlConsoleIdSource_Nand ? g_cid.id : "(no id)",
         author ? "read" : "not read");
    const bool again = told && bl_console_id_same(&last, &g_cid);
    told = true;
    switch (g_cid.source) {
    case BlConsoleIdSource_Nand:
        if (g_cid.former[0])
            ALOG(again ? BL_LOG_DEBUG : BL_LOG_INFO, "id", "console id %s made from the NAND; it was %s: published as the former id", g_cid.id, g_cid.former);
        else
            ALOG(BL_LOG_DEBUG, "id", "console id %s, made from the NAND%s", g_cid.id, before[0] ? " (link.conf agrees)" : " (link.conf holds none)");
        break;
    case BlConsoleIdSource_Stored:
        ALOG(again ? BL_LOG_DEBUG : BL_LOG_WARN, "id", "console id %s kept from link.conf: the NAND's could not be used (a reinstall will draw a new one)", g_cid.id);
        break;
    default:
        ALOG(again ? BL_LOG_DEBUG : BL_LOG_ERROR, "id", "no console id: link.conf holds none and the NAND's could not be read");
        break;
    }
}

// link.conf's sealed password, opened with the console's key the apps sealed it
// with. Never on a Switch 2 yet: spl was never tried in a kaiHEN plugin, and no
// app seals there; a box from another console is typed again.
static bool link_key(AgentOutboxEnv *env, uint8_t key[16])
{
#ifdef __SWITCH2__
    (void)env;
    (void)key;
    return false;
#else
    memset(env, 0, sizeof(*env));
    agent_outbox_platform(env);
    return env->console_key(key);
#endif
}

static bool link_open(void *ctx, const char *box, char *clear, size_t cap)
{
    (void)ctx;
    AgentOutboxEnv env;
    uint8_t key[16], room[SEALED_BOX_ROOM(BL_LINK_BOX_MAX)];
    if (!link_key(&env, key)) return false;
    const long n = sealed_box_open(env.crypto, SEALED_SHARED_ID, key, box, strlen(box), room, sizeof(room));
    const bool ok = n > 0 && (size_t)n < cap;
    if (ok) memcpy(clear, room, (size_t)n + 1);
    memset(room, 0, sizeof(room));
    memset(key, 0, sizeof(key));
    return ok;
}

static const char *const PASSWORD_STATES[] = { "none", "in clear", "sealed", "sealed, not opened" };

static void load_conf(void)
{
    sync_conf_defaults(&g_conf);
    const size_t n = read_file(CONF_PATH, g_text, sizeof(g_text));
    g_conf_ok = n > 0 && sync_conf_parse(&g_conf, g_text, n);
    // The broker's settings are link.conf's alone.
    const size_t l = read_file(LINK_PATH, g_text, sizeof(g_text));
    bl_link_conf_defaults(&g_link);
    if (l > 0) {
        bl_link_conf_parse(&g_link, g_text, l);
        static const BlLinkKey key = { .open = link_open };
        const BlLinkPassword password = bl_link_conf_unlock(&g_link, &key);
        ALOG(password == BlLinkPassword_Locked ? BL_LOG_WARN : BL_LOG_DEBUG, "conf", "link.conf broker secret: %s",
             PASSWORD_STATES[password]);
        sync_conf_from_link(&g_conf, &g_link);
        g_conf_ok = true;
    }
    log_hide(BlRedact_Broker, g_conf.host);
    // Nor does the password reach it in what an app sends or is sent.
    mutexLock(&g_lock);
    agent_relay_set_secret(&g_relay, g_conf.password);
    mutexUnlock(&g_lock);
    g_conf.emummc = g_emummc;   // this system's device (sync_conf_device_id)
    apply_console_id();
    g_conf_mtime = mtime_of(CONF_PATH);
    g_link_mtime = mtime_of(LINK_PATH);
    ALOG(BL_LOG_DEBUG, "conf", "sync.conf %u B, link.conf %u B: %s, link %s, %.64s:%u %s, policy %d, poll %u s, order delay %u min",
         (unsigned)n, (unsigned)l, g_conf_ok ? "read" : "unreadable", g_conf.enabled ? "on" : "off", g_conf.host,
         (unsigned)g_conf.port, g_conf.tls ? "tls" : "tcp", (int)g_conf.policy, (unsigned)g_conf.poll_s,
         (unsigned)g_conf.order_ttl_min);
    ALOG(BL_LOG_VERBOSE, "conf", "publish: activity %d, games %d, icons %d, serial %d; remote timer writes %d, ha discovery %d",
         g_conf.publish_activity, g_conf.publish_games, g_conf.publish_icons, g_conf.publish_serial,
         g_conf.remote_timer_writes, g_conf.ha_discovery);
}

// PlayGuard's module: carried only while its registry file
// (config/boreale/apps/playguard.conf, written by PlayGuard) unlocks it and
// its .nro is still on the SD card. Without it the agent publishes the
// console's own documents and relays, reads no parental controls, takes no
// order of PlayGuard's and does not announce it.
static bool g_module_on;

// The `version` PlayGuard wrote in that file at its last start: what the
// documents say of the app when no session has said it since the agent
// started (remember_app_version).
static char g_conf_app_version[AGENT_VERSION_MAX];

static bool module_read(void)
{
    static BlApp app;
    char rel[BL_APP_PATH_MAX], path[BL_APP_PATH_MAX + 8];
    if (!bl_app_path("playguard", rel, sizeof(rel))) return false;
    snprintf(path, sizeof(path), "sdmc:/%s", rel);
    const size_t n = read_file(path, g_text, sizeof(g_text));
    bl_app_defaults(&app);
    if (n) bl_app_parse(&app, g_text, n);
    // Kept even when the module is off (the app is installed, only its .nro or
    // `publish` says otherwise); a read that failed keeps the last one.
    if (n && app.version[0]) snprintf(g_conf_app_version, sizeof(g_conf_app_version), "%.*s", AGENT_VERSION_MAX - 1, app.version);
    if (!bl_app_unlocks(&app)) {
        ALOG(BL_LOG_VERBOSE, "agent", "PlayGuard's registry: %s, does not unlock the module", n ? "read" : "absent");
        return false;
    }
    snprintf(path, sizeof(path), "sdmc:/%s", app.nro);
    const bool there = exists(path);
    ALOG(BL_LOG_VERBOSE, "agent", "PlayGuard's registry: unlocked, version %.47s, .nro %s", g_conf_app_version, there ? "present" : "missing");
    return there;
}

// Off only after a few reads in a row: a card that did not answer once must
// not clear the module's documents from the broker.
#define MODULE_OFF_READS 3

static void module_refresh(void)
{
    static unsigned off_reads;
    const bool on = module_read();
    off_reads = on ? 0 : off_reads + 1;
    if (!on && off_reads && g_module_on) ALOG(BL_LOG_DEBUG, "agent", "module read off (%u/%u)", off_reads, (unsigned)MODULE_OFF_READS);
    if (on == g_module_on || (!on && off_reads < MODULE_OFF_READS)) return;
    g_module_on = on;
    if (g_engine_on) sync_engine_set_module(&g_engine, on);
    ALOG(BL_LOG_INFO, "agent", "PlayGuard's module is %s", on ? "on" : "off");
}

static SyncRecordsFile g_records_file;   // agent_state.txt as read

static void save_records(void)
{
    char out[768];
    const size_t n = sync_records_file_write(&g_records_file, &g_records, out, sizeof(out));
    if (n) write_file(AGENT_STATE, out, n);
    ALOG(BL_LOG_DEBUG, "records", "saved (%u B)", (unsigned)n);
    mutexLock(&g_lock);
    g_shared.records.valid = 1;
    g_shared.records.records = g_records;
    mutexUnlock(&g_lock);
}

// PlayGuard's records when it saved after the agent last did, else the agent's
// (sync_records_agent_newer).
static void load_records(void)
{
    const size_t n = read_file(NRO_STATE, g_text, sizeof(g_text));
    agent_nro_parse(&g_nro, n ? g_text : NULL, n);
    g_nro_mtime = mtime_of(NRO_STATE);
    // Read in any case: its schema and the keys it does not know are kept.
    const size_t m = read_file(AGENT_STATE, g_text, sizeof(g_text));
    sync_records_file_parse(&g_records_file, &g_records, m ? g_text : "", m);
    const bool own = !g_nro.known || (m && sync_records_agent_newer(g_nro.save, g_records_file.nro_save, g_nro_mtime < mtime_of(AGENT_STATE)));
    if (g_nro.known) g_records_file.nro_save = g_nro.save;
    if (!own) {
        g_records = g_nro.records;
        ALOG(BL_LOG_DEBUG, "records", "taken from PlayGuard's nro_state.txt (%u B)", (unsigned)n);
    } else {
        ALOG(BL_LOG_DEBUG, "records", "taken from agent_state.txt (%u B)%s", (unsigned)m, g_nro.known ? ", older than the agent's" : "");
    }
    mutexLock(&g_lock);
    g_shared.records.valid = 1;
    g_shared.records.records = g_records;
    mutexUnlock(&g_lock);
}

static bool may_write(void)
{
    return agent_may_write(&g_nro, g_firmware);
}

// ---- the console ----

// "YYYY-MM-DD" of a local time (`out` holds 11 bytes).
static void date_of(const LocalTime *t, char out[11])
{
    char text[24];
    snprintf(text, sizeof(text), "%04u-%02u-%02u", (unsigned)t->year % 10000u, (unsigned)t->month % 100u,
             (unsigned)t->day % 100u);
    memcpy(out, text, 10);
    out[10] = '\0';
}

static void today_text(char out[11], int *weekday)
{
    LocalTime t;
    u64 now = 0;
    if (time_local_now(&now, &t)) {
        date_of(&t, out);
        if (weekday) *weekday = t.wday;
    } else {
        out[0] = '\0';
        if (weekday) *weekday = -1;
    }
}

// Each account's time on day k (days back), in `out`: NULL when not known.
static const SyncAccountTime *accounts_of(int k, SyncAccountTime out[PLAYSTATS_MAX_ACCOUNTS], size_t *n)
{
    *n = 0;
    if (g_n_accounts == SIZE_MAX) return NULL;
    for (size_t i = 0; i < g_n_accounts; i++) {
        out[i].uid[0] = g_accounts[i].uid[0];
        out[i].uid[1] = g_accounts[i].uid[1];
        out[i].seconds = g_accounts[i].day_s[k];
    }
    *n = g_n_accounts;
    return out;
}

// What each title is (sync_titles.h): PlayGuard's titles.txt, read with
// each read of the play log; without it, or for a title it does not list
// (one installed since PlayGuard last ran), the title's ID says.
static SyncTitles g_titles;

static void load_titles(void)
{
    const size_t n = read_file(TITLES, g_text, sizeof(g_text));
    sync_titles_parse(&g_titles, g_text, n);
}

// Which account plays each homebrew (sync_owners.h): PlayGuard's
// homebrew_owners.json, read with each read of the play log. Nobody when it is
// absent, unreadable, of a newer schema, or still changing after a few tries:
// the accounts then have the console's own figures alone.
static PlayLogOwners g_owners;

#define OWNERS_TRIES    3
#define OWNERS_RETRY_NS 50000000ULL   // PlayGuard puts its new file in place of the old one: a moment
#define OWNERS_TOKENS   1024          // four a title: more than g_text holds

// NULL when read, else why not. `*again`: another try may do better.
static const char *owners_read_once(bool *absent, bool *again)
{
    struct stat a, b;
    *absent = false;
    *again = true;
    memset(&g_owners, 0, sizeof(g_owners));
    if (stat(OWNERS_JSON, &a) != 0) {
        *absent = true;
        return "absent";
    }
    if (a.st_size >= (off_t)sizeof(g_text)) {
        *again = false;
        return "too long";
    }
    const size_t n = read_file(OWNERS_JSON, g_text, sizeof(g_text));
    if (stat(OWNERS_JSON, &b) != 0 || a.st_size != b.st_size || a.st_mtime != b.st_mtime || (off_t)n != b.st_size)
        return "changed while it was read";
    // From the heap, and given back before the play log asks for far more.
    BlJTok *toks = malloc(OWNERS_TOKENS * sizeof(*toks));
    if (!toks) return "not read (out of memory)";
    const SyncOwnersStatus st = sync_owners_parse(&g_owners, g_text, n, toks, OWNERS_TOKENS);
    free(toks);
    *again = st == SyncOwners_Unreadable;
    switch (st) {
    case SyncOwners_Read:    return NULL;
    case SyncOwners_Newer:   return "of a newer schema";
    case SyncOwners_TooLong: return "too long";
    default:                 return "unreadable";
    }
}

static void load_owners(void)
{
    static const char *last = "";         // what the journal said last: told again only when it changes
    static unsigned last_n, last_skipped;
    static bool had;                      // the last read found owners
    const char *why = NULL;
    bool absent = false, again = false;
    for (int i = 0; i < OWNERS_TRIES; i++) {
        if (i) svcSleepThread(OWNERS_RETRY_NS);
        why = owners_read_once(&absent, &again);
        // No file is the usual case; one that was there a moment ago may be being replaced.
        if (!why || !again || (absent && !had)) break;
        ALOG(BL_LOG_VERBOSE, "owners", "homebrew_owners.json %s (try %d/%d)", why, i + 1, OWNERS_TRIES);
    }
    had = !why;
    const bool news = why != last || g_owners.n != last_n || g_owners.skipped != last_skipped;
    if (why && !absent)
        ALOG(news ? BL_LOG_WARN : BL_LOG_VERBOSE, "owners", "homebrew_owners.json %s: no homebrew counted for an account", why);
    else if (why)
        ALOG(news ? BL_LOG_INFO : BL_LOG_VERBOSE, "owners", "no homebrew_owners.json: no homebrew counted for an account");
    else
        ALOG(news ? BL_LOG_INFO : BL_LOG_VERBOSE, "owners", "%u homebrew(s) counted for %u account(s)", (unsigned)g_owners.n,
             (unsigned)g_owners.n_accounts);
    if (g_owners.skipped)
        ALOG(news ? BL_LOG_WARN : BL_LOG_VERBOSE, "owners", "%u entry(ies) of homebrew_owners.json left out", (unsigned)g_owners.skipped);
    last = why;
    last_n = g_owners.n;
    last_skipped = g_owners.skipped;
}

static void read_activity(uint64_t now_ms, bool force)
{
    if (!force && g_activity_at && now_ms - g_activity_at < ACTIVITY_EVERY_MS) return;
    g_activity_at = now_ms;
    u64 now = 0;
    Result rc = 0;
    const char *was = phase("homebrew_owners.json (SD card)");
    load_owners();
    phase("the play log (pdm)");
    const uint64_t t0 = bl_now_ms();
    g_n_totals = playstats_days(g_totals, PLAYSTATS_MAX, &now, g_day_wday, &g_playing, &g_playing_since, &g_waiting,
                                &g_owners, g_accounts, PLAYSTATS_MAX_ACCOUNTS, &g_n_accounts, &rc);
    phase(was);
    g_activity_ok = R_SUCCEEDED(rc);
    const uint64_t t1 = bl_now_ms();
    phase("titles.txt (SD card)");
    load_titles();
    phase(was);
    g_activity_s = 0;
    for (size_t i = 0; i < g_n_totals; i++) g_activity_s += g_totals[i].today_s;
    ALOG(g_activity_ok ? BL_LOG_DEBUG : BL_LOG_WARN, "pdm", "play log: %u game(s), %u account(s), today %u s, rc 0x%x, %u ms (titles %u ms)%s",
         (unsigned)g_n_totals, (unsigned)(g_n_accounts == SIZE_MAX ? 0 : g_n_accounts), (unsigned)g_activity_s, (unsigned)rc,
         (unsigned)(t1 - t0), (unsigned)(bl_now_ms() - t1), force ? " (forced)" : "");
    if (!g_activity_ok) {
        g_activity_len = 0;
        return;
    }
    ALOG(BL_LOG_VERBOSE, "pdm", "now playing %016llX since %llu, waiting %016llX", (unsigned long long)g_playing,
         (unsigned long long)g_playing_since, (unsigned long long)g_waiting);
    // Today's document (k = 0).
    static SyncAppTime apps[PLAYSTATS_MAX];
    size_t n = 0;
    for (size_t i = 0; i < g_n_totals; i++)
        if (g_totals[i].today_s) apps[n++] = (SyncAppTime){ g_totals[i].app_id, g_totals[i].today_s };
    char date[11];
    today_text(date, NULL);
    SyncActivity a;
    memset(&a, 0, sizeof(a));
    a.source = "agent";
    a.ts = now;
    a.local_date = date;
    // Only games by their ID: the homebrews' time as one total.
    a.n_apps = sync_titles_games_only(&g_titles, apps, n, &a.homebrew_s);
    a.apps = apps;
    a.now_playing = g_playing;
    a.now_playing_since = g_playing_since;
    a.now_playing_kind = sync_titles_kind(&g_titles, g_playing);
    static SyncAccountTime accounts[PLAYSTATS_MAX_ACCOUNTS];
    a.accounts = accounts_of(0, accounts, &a.n_accounts);
    g_activity_len = sync_activity_build(&a, g_activity, sizeof(g_activity));
}

// A finished day (k days back) from the last read.
static size_t final_doc(int k, const char *date, char *out, size_t cap)
{
    static SyncAppTime apps[PLAYSTATS_MAX];
    size_t n = 0;
    for (size_t i = 0; i < g_n_totals; i++)
        if (g_totals[i].day_s[k]) apps[n++] = (SyncAppTime){ g_totals[i].app_id, g_totals[i].day_s[k] };
    u64 now = 0;
    time_local_now(&now, NULL);
    SyncActivity a;
    memset(&a, 0, sizeof(a));
    a.source = "agent";
    a.ts = now;
    a.local_date = date;
    a.final = true;
    a.n_apps = sync_titles_games_only(&g_titles, apps, n, &a.homebrew_s);
    a.apps = apps;
    static SyncAccountTime accounts[PLAYSTATS_MAX_ACCOUNTS];
    a.accounts = accounts_of(k, accounts, &a.n_accounts);
    return sync_activity_build(&a, out, cap);
}

// The game's name PlayGuard last wrote (names.txt), "" when unknown.
static void name_of(u64 app_id, char *out, size_t cap)
{
    out[0] = '\0';
    if (!app_id) return;
    char id[17];
    snprintf(id, sizeof(id), "%016llX", (unsigned long long)app_id);
    const size_t n = read_file(NAMES, g_text, sizeof(g_text));
    for (size_t at = 0; at < n;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        if (len < 18 || line[16] != '=' || strncmp(line, id, 16)) continue;
        size_t name_len = len - 17;
        if (name_len && line[17 + name_len - 1] == '\r') name_len--;
        if (name_len >= cap) name_len = cap - 1;
        memcpy(out, line + 17, name_len);
        out[name_len] = '\0';
        return;
    }
}

static size_t host_profiles(void *ctx, char (*names)[SYNC_PROFILE_MAX], size_t max);
static bool profile_days(void *ctx, const char *name, uint16_t days[7]);

static void readings_nickname(char out[0x80]);

// PlayGuard's version: its session's Hello when there is one (kept after it
// closes), else the `version` of its registry file, which survives an agent
// restart; the state and the system documents both publish it.
static char g_app_version[AGENT_VERSION_MAX];

// When PlayGuard last opened and closed, from the sessions the agent saw
// (sync_seen.h): kept on the SD card so that a restarted agent, or a console
// restarted with PlayGuard closed, still says it. The state document's
// console.app_launched and console.app_closed.
static SyncSeen g_seen;

static void seen_load(void)
{
    char text[SYNC_SEEN_KEPT_MAX + 128];
    const size_t n = read_file(APP_SEEN, text, sizeof(text));
    sync_seen_parse(&g_seen, n ? text : "", n);
    ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard seen: opened %llu, closed %llu%s", (unsigned long long)g_seen.launched,
         (unsigned long long)g_seen.closed, sync_seen_may_write(&g_seen) ? "" : " (file of a newer schema, kept as it is)");
}

// `opened`: the session just opened, else closed.
static void seen_note(bool opened)
{
    u64 now = 0;
    if (!time_local_now(&now, NULL) || !now) {
        ALOG(BL_LOG_WARN, "ipc", "PlayGuard %s: the clock is not known, the time is not noted", opened ? "opened" : "closed");
        return;
    }
    if (!(opened ? sync_seen_opened(&g_seen, now) : sync_seen_closed(&g_seen, now))) return;
    char out[SYNC_SEEN_KEPT_MAX + 128];
    const size_t n = sync_seen_write(&g_seen, out, sizeof(out));
    if (!n) {
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard seen: not written (%s)", sync_seen_may_write(&g_seen) ? "does not fit" : "newer schema");
        return;
    }
    if (!write_file(APP_SEEN, out, n)) ALOG(BL_LOG_WARN, "ipc", "cannot write app_seen.txt");
    else ALOG(BL_LOG_VERBOSE, "ipc", "PlayGuard seen: app_seen.txt written (%u B)", (unsigned)n);
}

static const char *remember_app_version(void)
{
    mutexLock(&g_lock);
    if (g_shared.app_session && g_shared.app_version[0])
        snprintf(g_app_version, sizeof(g_app_version), "%s", g_shared.app_version);
    mutexUnlock(&g_lock);
    if (g_app_version[0]) return g_app_version;
    return g_conf_app_version[0] ? g_conf_app_version : NULL;
}

static void cards_feed(const SyncSnapshot *s);

static size_t own_state(char *out, size_t cap)
{
    static PctlStatus st;
    static PtState pt;
    static PtSample sample;
    static SysInfo si;
    const char *was = phase("the console's state (pctl)");
    const uint64_t t0 = bl_now_ms();
    pctl_status_fetch(&st);
    const uint64_t t1 = bl_now_ms();
    pctl_play_timer_query(&pt);
    const uint64_t t2 = bl_now_ms();
    pctl_play_timer_sample(&sample);
    const uint64_t t3 = bl_now_ms();
    phase(was);
    ALOG(BL_LOG_DEBUG, "pctl", "state read in %u ms (status %u, timer %u, sample %u); timer %s, spent %u s (rc 0x%x/0x%x)",
         (unsigned)(t3 - t0), (unsigned)(t1 - t0), (unsigned)(t2 - t1), (unsigned)(t3 - t2),
         pt.fw_supported && pt.valid ? "valid" : "not readable", (unsigned)(sample.spent_ns / 1000000000ULL),
         (unsigned)sample.session_rc, (unsigned)sample.spent_rc);
    ALOG(BL_LOG_VERBOSE, "pctl", "timer: alarm_only %d, alarm_disabled %d (valid %d), days %d,%d,%d,%d,%d,%d,%d",
         pt.alarm_only, pt.alarm_disabled, pt.alarm_disabled_valid,
         (int)pt.day_min[0], (int)pt.day_min[1], (int)pt.day_min[2], (int)pt.day_min[3], (int)pt.day_min[4], (int)pt.day_min[5],
         (int)pt.day_min[6]);
    sysinfo_get(&si);
    char nickname[0x80];
    readings_nickname(nickname);
    bool accurate = false;
    const bool accurate_ok = R_SUCCEEDED(time_network_accuracy(&accurate));
    char date[11];
    int weekday = -1;
    today_text(date, &weekday);
    u64 now = 0;
    LocalTime local;
    const bool local_ok = time_local_now(&now, &local);
    const SyncStatus *ls = sync_engine_status(&g_engine);

    SyncSnapshot s;
    memset(&s, 0, sizeof(s));
    s.source = "agent";
    s.ts = now;
    s.local_date = date;
    s.weekday = weekday;
    s.local_min_ok = local_ok;
    s.local_min = local_ok ? local.hour * 60 + local.minute : 0;
    s.clock_accurate_ok = accurate_ok;
    s.clock_accurate = accurate;
    s.conf = &g_conf;
    s.sys = &si;
    s.nickname = nickname;
    s.app_version = remember_app_version();
    s.app_launched = g_seen.launched;
    s.app_closed = g_seen.closed;
    s.agent_version = AGENT_VERSION;
    s.agent_build = AGENT_BUILD;
    s.read_only = !may_write();
    s.status = &st;
    s.timer = &pt;
    s.spent_ok = R_SUCCEEDED(sample.session_rc) && R_SUCCEEDED(sample.spent_rc);
    s.spent_ns = sample.spent_ns;
    s.records = &g_records;
    // The pauses, as rules.json (read every minute by rules_tick) says them.
    static SyncBreaksView breaks_view;
    memset(&breaks_view, 0, sizeof(breaks_view));
    if (g_rules.valid) {
        breaks_view.enabled = g_rules.active && g_rules.breaks.enabled;
        breaks_view.interval_min = g_rules.breaks.interval_min;
        breaks_view.pause_min = g_rules.breaks.pause_min;
        uint64_t next = 0;
        if (g_rules.active && g_rules.breaks.enabled && sync_breaks_next(&g_breaks, &next)) breaks_view.next_ts = next;
        s.breaks = &breaks_view;
    }
    // The weekly budget, as rules.json says it and the last reading worked it out.
    static SyncWeekView week_view;
    week_view = g_week_view;
    week_view.enabled = g_rules.valid && g_rules.active && g_rules.week_budget_min;
    week_view.budget_min = g_rules.week_budget_min;
    if (!week_view.enabled) week_view.week_known = false;
    if (g_rules.valid) s.week = &week_view;
    s.activity_ok = g_activity_ok;
    s.activity_s = g_activity_s;
    // What is in front, from the newest events (the totals above are read
    // every 5 minutes, this with every state: within poll_s).
    {
        u64 playing = 0, since = 0, waiting = 0;
        load_titles();   // titles.txt: what each title is
        const char *front_was = phase("the play log's newest events (pdm)");
        const uint64_t f0 = bl_now_ms();
        g_front_ok = R_SUCCEEDED(playstats_front(&playing, &since, &waiting));
        ALOG(BL_LOG_VERBOSE, "pdm", "front read in %u ms: %s, playing %016llX, waiting %016llX", (unsigned)(bl_now_ms() - f0),
             g_front_ok ? "ok" : "failed", (unsigned long long)playing, (unsigned long long)waiting);
        if (g_front_ok && playing != g_playing) ALOG(BL_LOG_INFO, "pdm", "now playing %016llX (was %016llX)", (unsigned long long)playing, (unsigned long long)g_playing);
        if (g_front_ok) {
            g_playing = playing;
            g_playing_since = since;
            g_waiting = waiting;
        }
        phase(front_was);
    }
    s.now_playing = g_playing;
    s.now_playing_since = g_playing_since;
    s.now_playing_kind = sync_titles_kind(&g_titles, g_playing);
    // Nothing in front: the HOME menu (or an applet), a game waiting or not.
    s.now = !(g_front_ok || g_activity_ok) ? SyncNow_Unknown : g_waiting ? SyncNow_Suspended : SyncNow_Home;
    char playing_name[129];
    name_of(g_playing, playing_name, sizeof(playing_name));
    s.now_playing_name = playing_name[0] ? playing_name : NULL;
    s.agent = true;
    s.last_result = ls->last_result;
    static char profiles[16][SYNC_PROFILE_MAX];
    s.n_profiles = host_profiles(NULL, profiles, 16);
    s.profiles = profiles;
    // The profile in effect: the saved one whose seven limits are the timer's,
    // or the week the parent set while the rules hold the timer below it.
    const uint16_t *set = g_rules.valid && g_rules.active && !g_records.console_lock ? g_rules.nominal : pt.day_min;
    for (size_t i = 0; i < s.n_profiles && pt.fw_supported && pt.valid && !s.profile_now; i++) {
        uint16_t days[7];
        if (profile_days(NULL, profiles[i], days) && !memcmp(days, set, sizeof(days))) s.profile_now = profiles[i];
    }
    // What changed since the last snapshot (a game started, a few minutes
    // left, games blocked): events, published after this state.
    if (!g_cards_reading) {
        static SyncWatch watch;
        SyncNotice notices[SYNC_NOTICE_MAX];
        const size_t n_notices = sync_watch_step(&watch, &s, notices);
        sync_engine_notices(&g_engine, notices, n_notices);
    }
    cards_feed(&s);
    return sync_state_build(&s, out, cap);
}

// ---- the engine's host ----

static size_t host_state(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    g_conf.guarded = sync_engine_guarded(&g_engine);   // the policy it says
    // PlayGuard in front: its document (it is the one reading pctl now).
    mutexLock(&g_lock);
    const bool front = agent_app_in_front(&g_shared);
    size_t n = 0;
    if (front && g_shared.state_info.len && g_shared.state_info.len < cap) {
        n = g_shared.state_info.len;
        memcpy(out, g_shared.state, n);
    }
    mutexUnlock(&g_lock);
    if (front) return n;
    return own_state(out, cap);
}

static size_t host_activity(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    mutexLock(&g_lock);
    const bool front = agent_app_in_front(&g_shared);
    size_t n = 0;
    if (front && g_shared.activity_info.len && g_shared.activity_info.len < cap) {
        n = g_shared.activity_info.len;
        memcpy(out, g_shared.activity, n);
    }
    mutexUnlock(&g_lock);
    if (front) return n;
    read_activity(bl_now_ms(), false);
    if (!g_activity_len || g_activity_len >= cap) return 0;
    memcpy(out, g_activity, g_activity_len);
    return g_activity_len;
}

static bool profile_days(void *ctx, const char *name, uint16_t days[7])
{
    (void)ctx;
    const size_t n = read_file(PROFILES, g_text, sizeof(g_text));
    for (size_t at = 0; at < n;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        const char *eq = memchr(line, '=', len);
        if (!eq || line[0] == '#') continue;
        size_t name_len = len - (size_t)(eq + 1 - line);
        if (name_len && eq[name_len] == '\r') name_len--;
        if (name_len != strlen(name) || memcmp(eq + 1, name, name_len)) continue;
        unsigned v[7];
        if (sscanf(line, "%u,%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) != 7) return false;
        for (int d = 0; d < 7; d++) days[d] = (uint16_t)v[d];
        return true;
    }
    return false;
}

static void append_event(const char *entity, const char *payload, const SyncOutcome *o)
{
    // One line per order the agent carried out itself, for PlayGuard's
    // history: tab-separated (agent_events.log, docs/sync-protocol.md).
    char line[400], shown[SYNC_PAYLOAD_MAX];
    // A profile's name may hold any character: a tab or a line break would break the line.
    snprintf(shown, sizeof(shown), "%s", payload);
    for (char *p = shown; *p; p++)
        if ((unsigned char)*p < 0x20) *p = ' ';
    u64 now = 0;
    time_local_now(&now, NULL);
    int at = snprintf(line, sizeof(line), "%llu\t%s\t%s\t%d\t%s\t%d\t%d\t%s\t", (unsigned long long)now, entity,
                      shown, o->applied ? 1 : 0, sync_reason_name(o->reason), (int)o->change, o->n,
                      o->source ? o->source : "remote");
    for (int i = 0; i < o->n && at > 0 && at < (int)sizeof(line); i++)
        at += snprintf(line + at, sizeof(line) - (size_t)at, i ? ",%d" : "%d", o->before[i]);
    if (at > 0 && at < (int)sizeof(line)) at += snprintf(line + at, sizeof(line) - (size_t)at, "\t");
    for (int i = 0; i < o->n && at > 0 && at < (int)sizeof(line); i++)
        at += snprintf(line + at, sizeof(line) - (size_t)at, i ? ",%d" : "%d", o->after[i]);
    if (at > 0 && at < (int)sizeof(line)) at += snprintf(line + at, sizeof(line) - (size_t)at, "\t%d", o->console_lock_after);
    if (at <= 0 || at >= (int)sizeof(line) - 1) return;
    line[at++] = '\n';
    FILE *f = open_write(AGENT_EVENTS, true);
    if (!f) return;
    fwrite(line, 1, (size_t)at, f);
    fclose(f);
}

// The records on the SD card before the console changes (sync_exec's
// save_records): agent_state.txt.
static bool save_records_first(void *ctx, const SyncRecords *r)
{
    (void)ctx;
    char out[768];
    const size_t n = sync_records_file_write(&g_records_file, r, out, sizeof(out));
    return n && write_file(AGENT_STATE, out, n);
}

// sync_exec's wait, and the time of day it needs, for the "time's up" screen.
static void wait_for_screen(void *ctx, uint32_t ms)
{
    (void)ctx;
    svcSleepThread((uint64_t)ms * 1000000ULL);
}

// sync/bedtime_off.txt, read before each use: PlayGuard writes it too.
static SyncBedtime g_bedtime;

static void load_bedtime(void)
{
    char text[256];
    const size_t n = read_file(AGENT_BEDTIME, text, sizeof(text));
    sync_bedtime_parse(&g_bedtime, n ? text : NULL, n);
}

static bool save_bedtime(void *ctx, const SyncBedtime *b)
{
    (void)ctx;
    char out[256];
    const size_t n = sync_bedtime_write(b, out, sizeof(out));
    return n && write_file(AGENT_BEDTIME, out, n);
}

static void screen_ctx(SyncExecCtx *ctx)
{
    load_bedtime();
    ctx->bedtime = &g_bedtime;
    ctx->save_bedtime = save_bedtime;
    u64 now = 0;
    LocalTime local;
    ctx->wait_ms = wait_for_screen;
    ctx->local_min_ok = time_local_now(&now, &local);
    ctx->local_min = ctx->local_min_ok ? local.hour * 60 + local.minute : 0;
}

static bool take_days(void *ctx, uint16_t days[7], uint8_t mask);
static void days_done(void *ctx, bool written);
static bool parent_today(void *ctx, uint16_t console, uint16_t *limit);

// Carries `in` out on the console. `parent`: the limits it gives are the
// parent's (take_days: rules.json's week takes them); else the local rules'
// own write. `timer_writes`: the play timer may be written.
static void exec_as(const SyncIntent *in, bool parent, bool timer_writes, SyncOutcome *out);

// `order`: from the broker, so under sync.conf's remote_timer_writes, and the
// limits it gives are the parent's; else the local rules' own write, always
// allowed.
static void exec_with(const SyncIntent *in, bool order, SyncOutcome *out)
{
    exec_as(in, order, !order || g_conf.remote_timer_writes, out);
}

static void exec_as(const SyncIntent *in, bool parent, bool timer_writes, SyncOutcome *out)
{
    const bool order = parent;
    char today[11];
    int weekday = -1;
    today_text(today, &weekday);
    SyncExecCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.remote_timer_writes = timer_writes;
    ctx.weekday = weekday;
    ctx.today = today;
    ctx.rec = &g_records;
    ctx.profile_days = profile_days;
    ctx.save_records = save_records_first;
    screen_ctx(&ctx);
    ctx.take_days = order ? take_days : NULL;
    ctx.days_done = order ? days_done : NULL;
    ctx.parent_today = order ? parent_today : NULL;
    core_set_read_only(!may_write());
    const char *was = phase("an order (pctl)");
    const uint64_t t0 = bl_now_ms();
    ALOG(BL_LOG_DEBUG, "exec", "kind %d, minutes %d, mask 0x%x, timer writes %s, read-only %s", (int)in->kind, (int)in->minutes,
         (unsigned)in->mask, timer_writes ? "allowed" : "not allowed", may_write() ? "no" : "yes");
    sync_exec(in, &ctx, out);
    phase(was);
    ALOG(out->applied ? BL_LOG_DEBUG : BL_LOG_INFO, "exec", "%s (%s) in %u ms, rc 0x%x, %d value(s) changed%s", out->applied ? "applied" : "not applied",
         sync_reason_name(out->reason), (unsigned)(bl_now_ms() - t0), (unsigned)out->rc, out->n, out->relock_failed ? ", relock failed" : "");
    if (out->records_changed) save_records();
}

static void exec_breaks(const SyncIntent *in, SyncOutcome *out);
static void exec_week_budget(const SyncIntent *in, SyncOutcome *out);
static void exec_group(const SyncIntent *in, const char *entity, bool limit_checked, SyncOutcome *out);
static bool bonus_is_the_groups(void);
static bool group_needs_answer(const SyncIntent *in, const char *entity, bool converted, SyncOutcome *out);

// The orders for the group that PlayGuard is asking the parent about (policy
// "ask"): carried out by the agent when the answer is yes. Kept by the order's
// id, the loop thread's alone.
typedef struct {
    uint32_t   id;          // 0: free
    bool       converted;   // a console's own extra time, the group's since it is linked
    SyncIntent intent;
    char       entity[SYNC_ENTITY_MAX];
} GroupAsk;
static GroupAsk g_group_asks[AGENT_ORDERS_MAX];

static GroupAsk *group_ask_of(uint32_t id)
{
    for (int i = 0; i < AGENT_ORDERS_MAX; i++)
        if (g_group_asks[i].id == id) return &g_group_asks[i];
    return NULL;
}

// The order left PlayGuard unanswered (closed, or never taken).
static void group_ask_drop(uint32_t id)
{
    GroupAsk *a = id ? group_ask_of(id) : NULL;
    if (a) a->id = 0;
}

// PlayGuard's answer `o` to order `id`: a confirmed order for the group is
// carried out here and `o` becomes what came of it. A refusal stays PlayGuard's.
static void group_answered(uint32_t id, SyncOutcome *o)
{
    GroupAsk *a = id ? group_ask_of(id) : NULL;
    if (!a) return;
    a->id = 0;
    if (!o->applied) {
        ALOG(BL_LOG_INFO, "group", "order %.40s: not confirmed on this console (%s), nothing changes for the group", a->entity, sync_reason_name(o->reason));
        return;
    }
    ALOG(BL_LOG_INFO, "group", "order %.40s confirmed on this console: carried out for the group", a->entity);
    sync_outcome_init(o);
    if (a->converted && !bonus_is_the_groups()) {   // unlinked, locked, stopped or no limit since it was asked
        ALOG(BL_LOG_INFO, "group", "order %.40s: the group no longer takes this console's extra time, nothing given", a->entity);
        o->reason = SyncReason_NoCommonLimit;
        return;
    }
    exec_group(&a->intent, a->entity, a->converted, o);
}

static void exec_order(const SyncIntent *in, const char *entity, const char *payload, SyncOutcome *out)
{
    if (sync_intent_is_breaks(in->kind)) {   // rules.json, not the console: nothing for the history either
        exec_breaks(in, out);
        return;
    }
    if (sync_intent_is_week_budget(in->kind)) {   // rules.json too
        exec_week_budget(in, out);
        return;
    }
    exec_with(in, true, out);
    if (out->applied && out->change == SyncChange_Limits) g_rules_at = 0;   // the rules look at the new week at once
    if (out->applied && out->changed) {
        // The history knows the extra time, not the answer that gave it.
        char min[8];
        snprintf(min, sizeof(min), "%u", (unsigned)in->minutes);
        const bool answer = sync_engine_order_approved(entity);
        append_event(answer ? "add_bonus_time" : entity, answer ? min : payload, out);
    }
}

static bool host_order(void *ctx, uint32_t id, const SyncIntent *intent, const char *entity, const char *payload,
                       bool retained, SyncOutcome *out)
{
    (void)ctx;
    // The broker public and without TLS: "auto" is "ask" (sync_conf_policy).
    g_conf.guarded = sync_engine_guarded(&g_engine);
    const SyncPolicy policy = sync_conf_policy(&g_conf);
    // Extra time for one linked console is the group's (counted once, whichever
    // console plays it). Under "ask" too when PlayGuard is here to confirm it
    // for the group; an older one confirms it for this console only.
    mutexLock(&g_lock);
    const bool confirms = agent_app_in_front(&g_shared) && g_shared.app_confirms_group;
    mutexUnlock(&g_lock);
    // The answer to the child's time request: the parent said yes beforehand
    // ("Time requests"), except through a public broker without TLS.
    const bool approved = sync_engine_order_approved(entity) && !g_conf.guarded;
    SyncIntent shared;
    bool for_group = false;
    if (intent->kind == SyncIntent_BonusTime && (policy == SyncPolicy_Auto || confirms || approved) && bonus_is_the_groups()) {
        ALOG(BL_LOG_INFO, "order", "#%u %.40s: this console is linked, the %u min are the group's", (unsigned)id, entity, (unsigned)intent->minutes);
        shared = *intent;
        shared.kind = SyncIntent_GroupBonusTime;
        intent = &shared;
        for_group = true;
    }
    // An order for the group of linked consoles (the common limit, the offline
    // buffer, the group's extra time) is group.json's, which the agent writes
    // PlayGuard open or not (group_save): never handed over, so that a
    // PlayGuard that does not know these orders is not asked to carry them out.
    if (sync_intent_is_group(intent->kind)) {
        ALOG(BL_LOG_DEBUG, "order", "#%u %.40s%s: kind %d, for the group, the agent's own", (unsigned)id, entity, retained ? " (retained)" : "",
             (int)intent->kind);
        ALOG(BL_LOG_VERBOSE, "order", "#%u payload %.100s", (unsigned)id, payload);
        if (policy != SyncPolicy_Auto && !approved) {
            // Nothing to ask about an order that would be refused, or that changes nothing.
            if (!group_needs_answer(intent, entity, for_group, out)) {
                ALOG(BL_LOG_INFO, "order", "%s: %s", entity, out->applied ? "applied" : sync_reason_name(out->reason));
                return true;
            }
            GroupAsk *a = confirms ? group_ask_of(id) : NULL;
            if (confirms && !a) a = group_ask_of(0);
            bool asked = false;
            if (a) {
                AgentOrder o;
                memset(&o, 0, sizeof(o));
                o.id = id;
                o.retained = retained;
                o.confirm = g_conf.guarded;
                snprintf(o.entity, sizeof(o.entity), "%s", entity);
                snprintf(o.payload, sizeof(o.payload), "%s", payload);
                o.intent = *intent;
                mutexLock(&g_lock);
                asked = agent_forward(&g_shared, &o);
                mutexUnlock(&g_lock);
            }
            if (asked) {
                a->id = id;
                a->converted = for_group;
                a->intent = *intent;
                snprintf(a->entity, sizeof(a->entity), "%s", entity);
                ALOG(BL_LOG_INFO, "order", "#%u %.40s: PlayGuard asks the parent, for all the linked consoles", (unsigned)id, entity);
                return false;   // PlayGuard answers it (OrderResult)
            }
            ALOG(BL_LOG_INFO, "order", "#%u %.40s waits (policy ask): %s", (unsigned)id, entity,
                 confirms ? "PlayGuard is busy" : "no PlayGuard in front that can confirm it for the group");
            out->reason = confirms ? SyncReason_Busy : SyncReason_Waiting;
            return true;
        }
        exec_group(intent, entity, for_group, out);
        ALOG(BL_LOG_INFO, "order", "%s: %s", entity, out->applied ? "applied" : sync_reason_name(out->reason));
        return true;
    }
    mutexLock(&g_lock);
    const bool front = agent_app_in_front(&g_shared);
    bool handed = false;
    // An app that does not know `confirm` would carry out under its "auto".
    const bool unasked = g_conf.guarded && g_conf.policy == SyncPolicy_Auto && !g_shared.app_confirms_orders;
    if (front && !unasked) {
        AgentOrder o;
        memset(&o, 0, sizeof(o));
        o.id = id;
        o.retained = retained;
        o.confirm = g_conf.guarded;
        snprintf(o.entity, sizeof(o.entity), "%s", entity);
        snprintf(o.payload, sizeof(o.payload), "%s", payload);
        o.intent = *intent;
        handed = agent_forward(&g_shared, &o);
    }
    mutexUnlock(&g_lock);
    ALOG(BL_LOG_DEBUG, "order", "#%u %.40s%s: kind %d, %s", (unsigned)id, entity, retained ? " (retained)" : "", (int)intent->kind,
         front ? (handed ? "handed to PlayGuard" : "PlayGuard is busy") : "PlayGuard is not in front");
    ALOG(BL_LOG_VERBOSE, "order", "#%u payload %.100s", (unsigned)id, payload);
    if (front && !unasked) {
        if (handed) return false;   // PlayGuard answers it (OrderResult)
        out->reason = SyncReason_Busy;
        return true;
    }
    // On its own the agent only carries out orders under "auto"; with "ask"
    // they wait (retained) for PlayGuard to confirm them on the console.
    if (policy != SyncPolicy_Auto && !approved) {
        ALOG(BL_LOG_INFO, "order", "#%u %.40s waits for PlayGuard (%s)", (unsigned)id, entity,
             g_conf.guarded ? "the broker is public without TLS: confirmed on the console" : "policy ask");
        out->reason = SyncReason_Waiting;
        return true;
    }
    exec_order(intent, entity, payload, out);
    ALOG(BL_LOG_INFO, "order", "%s: %s", entity, out->applied ? "applied" : sync_reason_name(out->reason));
    return true;
}

static size_t host_report(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    int at = snprintf(out, cap, "=== Boreale Link report ===\nagent version: %s\nagent build: %s\nagent source: %s, channel: %s\nfirmware: %s\n\n",
                      AGENT_VERSION, AGENT_BUILD[0] ? AGENT_BUILD : "unknown",
                      AGENT_SOURCE[0] ? AGENT_SOURCE : "unknown", AGENT_CHANNEL[0] ? AGENT_CHANNEL : "unknown", g_firmware);
    if (at < 0 || (size_t)at >= cap) return 0;
    const char *was = phase("a report (time, pctl)");
    time_clock_dump(out + at, cap - (size_t)at);
    at += (int)strlen(out + at);
    if ((size_t)at < cap - 1) pctl_dump(out + at, cap - (size_t)at);
    phase(was);
    const size_t n = strlen(out);
    // Kept on the SD card as PlayGuard's reports are, named as they are
    // (util/log_files.hpp: report_YYYYMMDD_HHMMSS[_n].txt, local time), so
    // About › Help & diagnostics lists, sends and prunes it with them.
    mkdir(DATA_DIR "/logs", 0777);
    mkdir(REPORTS_DIR, 0777);
    u64 now = 0;
    time_local_now(&now, NULL);
    LocalTime lt;
    const TimeRule *rule = time_console_rule();
    if (!rule->to_local(rule->ctx, now, &lt)) memset(&lt, 0, sizeof(lt));
    char stamp[24], path[128];
    snprintf(stamp, sizeof(stamp), "%04u%02u%02u_%02u%02u%02u", lt.year ? lt.year : 1970, lt.month ? lt.month : 1,
             lt.day ? lt.day : 1, lt.hour, lt.minute, lt.second);
    snprintf(path, sizeof(path), REPORTS_DIR "/report_%s.txt", stamp);
    for (unsigned k = 2; exists(path) && k < 100; k++)
        snprintf(path, sizeof(path), REPORTS_DIR "/report_%s_%u.txt", stamp, k);
    write_file(path, out, n);
    return n;
}

static size_t host_profiles(void *ctx, char (*names)[SYNC_PROFILE_MAX], size_t max)
{
    (void)ctx;
    const size_t n = read_file(PROFILES, g_text, sizeof(g_text));
    size_t count = 0;
    for (size_t at = 0; at < n && count < max;) {
        const char *line = g_text + at;
        const char *end = memchr(line, '\n', n - at);
        const size_t len = end ? (size_t)(end - line) : n - at;
        at += len + 1;
        const char *eq = memchr(line, '=', len);
        if (!eq || line[0] == '#') continue;
        size_t name_len = len - (size_t)(eq + 1 - line);
        if (name_len && eq[name_len] == '\r') name_len--;
        if (!name_len || name_len >= SYNC_PROFILE_MAX) continue;
        memcpy(names[count], eq + 1, name_len);
        names[count][name_len] = '\0';
        count++;
    }
    return count;
}

static void host_conf_changed(void *ctx, const SyncConf *conf)
{
    (void)ctx;
    // Home Assistant's discovery switch, and the old tree cleared
    // (legacy_prefix), change this way.
    ALOG(BL_LOG_DEBUG, "conf", "the engine changed sync.conf: ha discovery %d, legacy prefix \"%.40s\"", conf->ha_discovery,
         conf->legacy_prefix);
    g_conf.ha_discovery = conf->ha_discovery;
    memcpy(g_conf.legacy_prefix, conf->legacy_prefix, sizeof(g_conf.legacy_prefix));
    // A newer version's file, or one whose unknown lines did not all fit:
    // the switch holds until the agent restarts, the file is left as it is.
    if (sync_conf_unwritable(&g_conf)) return;
    const size_t n = sync_conf_write(&g_conf, g_text, sizeof(g_text));
    if (n && write_file(CONF_PATH, g_text, n)) g_conf_mtime = mtime_of(CONF_PATH);
}

static bool host_read_only(void *ctx)
{
    (void)ctx;
    return !may_write();
}

static uint64_t host_now_posix(void *ctx)
{
    (void)ctx;
    u64 now = 0;
    time_local_now(&now, NULL);
    return now;
}

// The sleeps the watchdog sees (see below), and the wake that follows: the
// network and the services come back one after the other, so what fails in
// the BL_AWAKE_GRACE_MS after a wake is told in Info, not as a warning.
static BlAwake g_awake;

static bool just_woke(void)
{
    return bl_awake_recent(&g_awake, bl_now_ms(), BL_AWAKE_GRACE_MS);
}

static BlLogLevel warn_unless_woke(void)
{
    return just_woke() ? BL_LOG_INFO : BL_LOG_WARN;
}

static void host_log(void *ctx, const char *line)
{
    (void)ctx;
    // The engine's and the session's words: a state told is Info, a refusal or a loss is a Warn
    // (Info in the minutes after a wake: the network is not back yet, the session tries again).
    const bool told = strstr(line, "online (") || strstr(line, "cleared");
    ALOG(told ? BL_LOG_INFO : warn_unless_woke(), "link", "%s", line);
}

// ---- the console's readings, off the loop ----
// The services of the console (psm, ts, omm, apm, nifm, set, set:sys, fs)
// are read by a thread of their own, below the loop in priority, into a copy
// the documents take: a call that hangs around a sleep makes the figures
// older, never stops the loop and its keep-alives. The model, the nickname
// and the region are read again every STATIC_EVERY_MS, the rest every
// poll_s; the space left and hekate every SPACE_EVERY_MS. A call that took
// long is in the log (console_info_watch), and one still under way past
// READ_STUCK_MS is named by the watchdog.
#define SPACE_EVERY_MS  (5 * 60 * 1000ULL)
#define STATIC_EVERY_MS (5 * 60 * 1000ULL)
#define READ_SLOW_MS    1500
#define READ_STUCK_MS   30000ULL
static Thread g_readings;
static ConsoleLive g_live_cache;
static ConsoleSpace g_sd_cache = { -1, -1 }, g_nand_cache = { -1, -1 };
static char g_hekate_cache[16];
static bool g_live_ready;   // under g_lock

static void watchdog_keep(const char *line);

static void readings_slow(const char *what, uint32_t ms)
{
    char took[16];
    snprintf(took, sizeof(took), "%lu", (unsigned long)ms);
    // `ms` is without the time asleep. Right after a wake the services answer late:
    // Info. The watchdog's file keeps the very long ones either way, and a read still stuck is named by the watchdog.
    ALOG(warn_unless_woke(), "read", "a read of %s took %s ms%s", what, took, just_woke() ? " (just after the console woke)" : "");
    if (ms >= 10000) {
        char line[AGENT_LOG_LINE];
        snprintf(line, sizeof(line), "a read of %s took %lu ms", what, (unsigned long)ms);
        watchdog_keep(line);
    }
}

static void readings_thread(void *arg)
{
    (void)arg;
    static ConsoleLive live;
    static ConsoleSpace sd = { -1, -1 }, nand = { -1, -1 };
    static char hekate[16];
    uint64_t statics_at = 0, space_at = 0;
    for (;;) {
        const uint64_t now = bl_now_ms();
        const bool with_statics = !statics_at || now - statics_at >= STATIC_EVERY_MS;
        const bool with_space = !space_at || now - space_at >= SPACE_EVERY_MS;
        const uint64_t r0 = bl_now_ms();
        if (with_statics) {
            statics_at = now ? now : 1;
            console_live_read(&live);
        } else {
            console_live_read_dynamic(&live);
        }
        const uint64_t r1 = bl_now_ms();
        ALOG(BL_LOG_VERBOSE, "read", "%s read in %u ms", with_statics ? "console (model, nickname, region, figures)" : "console figures", (unsigned)(r1 - r0));
        if (!space_at || now - space_at >= SPACE_EVERY_MS) {
            space_at = now ? now : 1;
            console_space_read(&sd, &nand);
            const uint64_t r2 = bl_now_ms();
            if (!console_hekate("sdmc:/", hekate)) hekate[0] = '\0';
            ALOG(BL_LOG_VERBOSE, "read", "space in %u ms (SD %lld MiB free, NAND %lld MiB free), hekate %.12s in %u ms", (unsigned)(r2 - r1),
                 (long long)sd.free_mb, (long long)nand.free_mb, hekate[0] ? hekate : "none", (unsigned)(bl_now_ms() - r2));
        }
        mutexLock(&g_lock);
        g_live_cache = live;
        g_sd_cache = sd;
        g_nand_cache = nand;
        memcpy(g_hekate_cache, hekate, sizeof(g_hekate_cache));
        g_live_ready = true;
        mutexUnlock(&g_lock);
        ALOG(BL_LOG_DEBUG, "read", "pass in %u ms (%s%s), next in %u s", (unsigned)(bl_now_ms() - now),
             with_statics ? "model, nickname, region" : "figures", with_space ? ", space, hekate" : "",
             (unsigned)(g_conf.poll_s < 10 ? 10 : g_conf.poll_s));
        const uint16_t every = g_conf.poll_s < 10 ? 10 : g_conf.poll_s;
        svcSleepThread((u64)every * 1000000000ULL);
    }
}

static void readings_start(void)
{
    console_info_watch(readings_slow, READ_SLOW_MS);
    console_live_init(&g_live_cache);
    if (R_SUCCEEDED(threadCreate(&g_readings, readings_thread, NULL, NULL, 0x4000, 0x30, -2))) threadStart(&g_readings);
    // The first documents want a console read: up to 3 s for it, no more.
    for (int i = 0; i < 60; i++) {
        mutexLock(&g_lock);
        const bool ready = g_live_ready;
        mutexUnlock(&g_lock);
        if (ready) return;
        svcSleepThread(50000000ULL);
    }
}

static void readings_nickname(char out[0x80])
{
    mutexLock(&g_lock);
    memcpy(out, g_live_cache.nickname, 0x80);
    mutexUnlock(&g_lock);
    out[0x80 - 1] = '\0';
}

// The system document: the console as last read, PlayGuard's version as its
// last session said it, the serial number only when sync.conf's
// publish_serial asks for it.
static SyncDevice g_device;   // the console as the last system document read it

static size_t host_system(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    static SysInfo si;
    static ConsoleLive live;
    static ConsoleSpace sd, nand;
    static char hekate[16];
    sysinfo_get(&si);
    mutexLock(&g_lock);
    live = g_live_cache;
    sd = g_sd_cache;
    nand = g_nand_cache;
    memcpy(hekate, g_hekate_cache, sizeof(hekate));
    mutexUnlock(&g_lock);
    sync_device_of(&si, &live, &g_device);
    const char *app_version = remember_app_version();
    u64 now = 0;
    time_local_now(&now, NULL);
    const struct mallinfo mi = mallinfo();
    const SyncAgentHealth health = { (uint32_t)(bl_now_ms() / 1000), (int32_t)mi.uordblks, INNER_HEAP_SIZE,
                                     BL_RELAY_PROTOCOL, AGENT_PROTOCOL, g_module_on };
    static BlLatest latest;
    mutexLock(&g_lock);
    const bool checks = g_checks_on;
    if (checks) latest = g_latest;
    mutexUnlock(&g_lock);
    char former_device_id[SYNC_ID_LEN + 1];
    sync_conf_id_to_device(g_conf.former_console_id, g_emummc, former_device_id);
    SyncSystem s = { now, &si, &live, &sd, &nand, hekate, app_version, AGENT_VERSION,
                     g_conf.publish_serial && g_nro.serial[0] ? g_nro.serial : NULL, &g_conf, &health,
                     checks ? &latest : NULL, AGENT_BUILD, bl_console_id_source_name(g_cid.source), former_device_id,
                     AGENT_SOURCE, AGENT_CHANNEL };
    const size_t built = sync_system_build(&s, out, cap);
    ALOG(BL_LOG_VERBOSE, "system", "document %u B; heap used %d of %d B, uptime %u s, checks %s", (unsigned)built, (int)mi.uordblks,
         INNER_HEAP_SIZE, (unsigned)(bl_now_ms() / 1000), checks ? "on" : "off");
    return built;
}

// The console for the discovery's device: as the last system document read
// it, or as the last console read when the discovery comes first (at the
// first connection).
static void host_device(void *ctx, SyncDevice *out)
{
    (void)ctx;
    if (!g_device.hos_version) {
        SysInfo si;
        ConsoleLive live;
        sysinfo_get(&si);
        mutexLock(&g_lock);
        live = g_live_cache;
        mutexUnlock(&g_lock);
        sync_device_of(&si, &live, &g_device);
    }
    *out = g_device;
}

// The Home Assistant integration's document, kept as it came for PlayGuard
// (sync_files::integration_file()): it reads it when it opens and warns of a
// newer release of the integration. Cleared: the file goes. It comes again
// at each connection: the same one is not written again.
static void host_integration(void *ctx, const char *doc, size_t len)
{
    (void)ctx;
    if (len == 0) {
        ALOG(BL_LOG_DEBUG, "link", "the integration's document cleared");
        remove(INTEGRATION);
        return;
    }
    ALOG(BL_LOG_VERBOSE, "link", "the integration's document: %u B", (unsigned)len);
    char kept[SYNC_INTEGRATION_MAX + 1];
    if (read_file(INTEGRATION, kept, sizeof(kept)) == len && !memcmp(kept, doc, len)) return;
    write_file(INTEGRATION, doc, len);
}

// Every Boréale homebrew's shared bell, from their files on the SD card.
static size_t host_notices(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    u64 now = 0;
    time_local_now(&now, NULL);
    return sync_notices_build("sdmc:/", (int64_t)now, out, cap);
}

// An order for another homebrew's module (the broker brought it): handed to
// the session of that module, which fetches it by bl:link.
static void relay_clock(void);

static void host_relay(void *ctx, const char *rel, const void *payload, size_t len, bool retained)
{
    (void)ctx;
    relay_clock();   // a retained order's age is judged on it
    mutexLock(&g_lock);
    g_relay.guarded = sync_engine_guarded(&g_engine);
    g_relay.order_ttl_min = sync_engine_order_ttl(&g_engine);
    agent_relay_deliver(&g_relay, rel, payload, len, retained);
    mutexUnlock(&g_lock);
}

// ---- who may relay (agent_access, config/boreale/) ----

#define GRANTS_PATH   "sdmc:/" BL_GRANTS_FILE
#define REQUESTS_PATH "sdmc:/" BL_REQUESTS_FILE
#define TOPICS_PATH   "sdmc:/" AGENT_TOPICS_FILE
#define ACTIVITY_PATH "sdmc:/" BL_ACTIVITY_FILE
#define ACCESS_CHECK_MS 2000ULL

// One reader at a time (the IPC thread on Hello and Open, the main loop):
// taken before g_lock, never under it. The card is read and the journal
// written without g_lock, which the journal takes.
static Mutex   g_access_lock;
static char    g_access_text[AGENT_TOPICS_TEXT > BL_GRANTS_TEXT ? AGENT_TOPICS_TEXT : BL_GRANTS_TEXT];
static BlJTok  g_access_toks[BL_GRANTS_TOKENS];

// What the core asks under g_lock: the registries read last, and the time.
static struct {
    char          module[BL_APP_MODULE_MAX];
    AgentRegistry registry;
} g_registries[AGENT_RELAY_SESSIONS + 2];
static size_t  g_registry_next;
static int64_t g_relay_now;

// relay-grants.json into the relay if it changed (`now`: whether it did or
// not). A read that failed, or a file that does not parse, keeps what was there.
static void relay_grants_load(bool now)
{
    static uint64_t seen_mtime;
    static off_t seen_size = -1;
    static BlGrants read;
    struct stat st;
    if (stat(GRANTS_PATH, &st) != 0) {
        if (errno == ENOENT) {
            mutexLock(&g_lock);
            memset(&g_relay.access.grants, 0, sizeof(g_relay.access.grants));
            mutexUnlock(&g_lock);
            seen_size = -1;
        }
        return;
    }
    const bool changed = st.st_size != seen_size || (uint64_t)st.st_mtime != seen_mtime;
    if (!now && !changed) return;
    const size_t n = read_file(GRANTS_PATH, g_access_text, BL_GRANTS_TEXT);
    if (!n) return;
    const BlGrantsRead how = bl_grants_parse(&read, g_access_text, n, g_access_toks, BL_GRANTS_TOKENS);
    seen_mtime = (uint64_t)st.st_mtime;
    seen_size = st.st_size;
    if (how == BlGrantsRead_Bad) {
        if (changed) ALOG(BL_LOG_WARN, "relay", "relay-grants.json does not read: the decisions are kept as they were");
        return;
    }
    mutexLock(&g_lock);
    g_relay.access.grants = read;   // empty for a newer schema: taken as absent
    mutexUnlock(&g_lock);
    if (changed)
        ALOG(BL_LOG_DEBUG, "relay", "relay-grants.json: %u decision(s)%s", (unsigned)read.count,
             how == BlGrantsRead_Newer ? ", of a newer schema" : "");
}

static AgentRegistry registry_read(const char *module)
{
    static BlApp app;
    static char text[2048];
    char rel[BL_APP_PATH_MAX], path[BL_APP_PATH_MAX + 8];
    if (!bl_app_path(module, rel, sizeof(rel))) return AgentRegistry_Absent;
    snprintf(path, sizeof(path), "sdmc:/%s", rel);
    const size_t n = read_file(path, text, sizeof(text));
    if (!n) return AgentRegistry_Absent;
    bl_app_defaults(&app);
    bl_app_parse(&app, text, n);
    if (app.read && app.file.schema >= 1 && app.file.schema <= BL_APP_SCHEMA && !app.publish) return AgentRegistry_Off;
    if (!bl_app_unlocks(&app)) return AgentRegistry_Absent;
    snprintf(path, sizeof(path), "sdmc:/%s", app.nro);
    return exists(path) ? AgentRegistry_On : AgentRegistry_Absent;
}

static void relay_registry_load(const char *module)
{
    const AgentRegistry read = registry_read(module);
    mutexLock(&g_lock);
    size_t at = 0;
    while (at < sizeof(g_registries) / sizeof(g_registries[0]) && strcmp(g_registries[at].module, module)) at++;
    if (at == sizeof(g_registries) / sizeof(g_registries[0]))
        at = g_registry_next++ % (sizeof(g_registries) / sizeof(g_registries[0]));
    snprintf(g_registries[at].module, sizeof(g_registries[at].module), "%s", module);
    g_registries[at].registry = read;
    mutexUnlock(&g_lock);
}

static AgentRegistry relay_registry(void *ctx, const char *module)
{
    (void)ctx;
    for (size_t i = 0; i < sizeof(g_registries) / sizeof(g_registries[0]); i++)
        if (!strcmp(g_registries[i].module, module)) return g_registries[i].registry;
    return AgentRegistry_Absent;
}

static int64_t relay_time(void *ctx)
{
    (void)ctx;
    return g_relay_now;
}

static const AgentRelayHost g_relay_host = {NULL, relay_registry, relay_time};

static void relay_clock(void)
{
    u64 now = 0;
    time_local_now(&now, NULL);
    mutexLock(&g_lock);
    g_relay_now = (int64_t)now;
    mutexUnlock(&g_lock);
}

uint32_t agent_relay_serve(int *slot, uint32_t cmd, AgentCall *c)
{
    char module[BL_APP_MODULE_MAX];
    if (agent_relay_asks(cmd, c, module)) {
        mutexLock(&g_access_lock);
        relay_grants_load(true);
        relay_registry_load(module);
        relay_clock();
        mutexUnlock(&g_access_lock);
    }
    mutexLock(&g_lock);
    const uint32_t rc = agent_relay_dispatch(&g_relay, slot, cmd, c);
    mutexUnlock(&g_lock);
    return rc;
}

// The main loop: what changed on the card, applied to the sessions.
static void relay_access_check(void)
{
    char open[AGENT_RELAY_SESSIONS][BL_APP_MODULE_MAX];
    size_t n = 0;
    mutexLock(&g_lock);
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++)
        if (agent_relay_module_at(&g_relay, i, open[n], sizeof(open[n]), NULL, 0)) n++;
    mutexUnlock(&g_lock);
    mutexLock(&g_access_lock);
    relay_grants_load(false);
    for (size_t i = 0; i < n; i++) relay_registry_load(open[i]);
    mutexUnlock(&g_access_lock);
    mutexLock(&g_lock);
    agent_relay_apply(&g_relay);
    mutexUnlock(&g_lock);
}

static void relay_access_load(void)
{
    size_t n = read_file(REQUESTS_PATH, g_access_text, BL_GRANTS_TEXT);
    if (n)
        g_relay.access.requests_newer =
            bl_requests_parse(&g_relay.access.requests, g_access_text, n, g_access_toks, BL_GRANTS_TOKENS) == BlGrantsRead_Newer;
    n = read_file(TOPICS_PATH, g_access_text, AGENT_TOPICS_TEXT);
    agent_access_topics_parse(&g_relay.access, g_access_text, n);
    n = read_file(ACTIVITY_PATH, g_access_text, BL_GRANTS_TEXT);
    const BlGrantsRead how = n ? bl_activities_parse(&g_relay.access.activity, g_access_text, n, g_access_toks, BL_GRANTS_TOKENS)
                               : BlGrantsRead_Bad;
    g_relay.access.activity_newer = how == BlGrantsRead_Newer;
    // Written even with nothing in it: the screen tells by the file that activity is recorded.
    g_relay.access.activity_dirty = how == BlGrantsRead_Bad;
    relay_grants_load(true);
    ALOG(BL_LOG_DEBUG, "relay", "%u request(s) waiting, %u decision(s)", (unsigned)g_relay.access.requests.count,
         (unsigned)g_relay.access.grants.count);
}

// Writes what the relay changed of its files. A write that failed is
// tried again at the next turn.
static void relay_access_save(void)
{
    static char out[AGENT_TOPICS_TEXT > BL_GRANTS_TEXT ? AGENT_TOPICS_TEXT : BL_GRANTS_TEXT];
    mutexLock(&g_lock);
    size_t n = 0;
    const bool requests = g_relay.access.requests_dirty && !g_relay.access.requests_newer;
    if (requests) n = bl_requests_write(&g_relay.access.requests, out, BL_GRANTS_TEXT);
    g_relay.access.requests_dirty = false;
    mutexUnlock(&g_lock);
    if (n && !write_file(REQUESTS_PATH, out, n)) {
        mutexLock(&g_lock);
        g_relay.access.requests_dirty = true;
        mutexUnlock(&g_lock);
    }
    mutexLock(&g_lock);
    n = 0;
    if (g_relay.access.topics_dirty && !g_relay.access.topics_newer)
        n = agent_access_topics_write(&g_relay.access, out, sizeof(out));
    g_relay.access.topics_dirty = false;
    mutexUnlock(&g_lock);
    if (n && !write_file(TOPICS_PATH, out, n)) {
        mutexLock(&g_lock);
        g_relay.access.topics_dirty = true;
        mutexUnlock(&g_lock);
    }
    mutexLock(&g_lock);
    n = 0;
    BlActivities *activity = &g_relay.access.activity;
    if (!activity->since && g_relay_now > 0) {
        activity->since = g_relay_now;
        g_relay.access.activity_dirty = true;
    }
    if (g_relay.access.activity_dirty && !g_relay.access.activity_newer) {
        n = bl_activities_write(activity, out, BL_GRANTS_TEXT);
        bl_activities_saved(activity);
    }
    g_relay.access.activity_dirty = false;
    mutexUnlock(&g_lock);
    if (n && !write_file(ACTIVITY_PATH, out, n)) {
        mutexLock(&g_lock);
        g_relay.access.activity_dirty = true;
        mutexUnlock(&g_lock);
    }
}

// The lines about the apps, written here: the core queues them under g_lock,
// which the journal takes.
static void relay_journal(void)
{
    for (;;) {
        char line[AGENT_RELAY_LINE_MAX];
        mutexLock(&g_lock);
        const bool got = agent_relay_take_line(&g_relay, bl_now_ms(), line);
        mutexUnlock(&g_lock);
        if (!got) return;
        ALOG(BL_LOG_INFO, "relay", "%s", line);
    }
}

// A revoked app's retained documents, emptied a few per turn.
static void relay_clear_revoked(void)
{
    size_t at = 0;
    for (int i = 0; i < 4; i++) {
        char module[BL_APP_MODULE_MAX], sub[BL_RELAY_SUB_MAX], topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
        mutexLock(&g_lock);
        const bool got = agent_access_to_clear(&g_relay.access, &at, module, sizeof(module), sub, sizeof(sub));
        mutexUnlock(&g_lock);
        if (!got || !bl_relay_topic(module, sub, topic, sizeof(topic))) break;
        if (sync_engine_publish_relay(&g_engine, topic, "", 0, true) != 0) break;
        ALOG(BL_LOG_INFO, "relay", "app=%s emptied: %.60s, the app was revoked", module, topic);
        mutexLock(&g_lock);
        agent_access_cleared(&g_relay.access, module, sub);
        mutexUnlock(&g_lock);
    }
}

// The orders done: their retained copy emptied, so that no later opening, nor
// a restart, hands one over again.
static void relay_empty_orders(void)
{
    size_t at = 0;
    for (int i = 0; i < 4; i++) {
        char module[BL_APP_MODULE_MAX], sub[BL_RELAY_SUB_MAX], topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
        mutexLock(&g_lock);
        // Once the file says so: a restart in between would hand it over again.
        const bool got = !g_relay.access.topics_dirty &&
                         agent_relay_to_empty(&g_relay, &at, module, sizeof(module), sub, sizeof(sub));
        mutexUnlock(&g_lock);
        if (!got || !bl_relay_topic(module, sub, topic, sizeof(topic))) break;
        if (sync_engine_publish_relay(&g_engine, topic, "", 0, true) != 0) break;
        ALOG(BL_LOG_DEBUG, "relay", "app=%s order %.60s emptied: it is done", module, sub);
        mutexLock(&g_lock);
        agent_access_emptied(&g_relay.access, module, sub);
        agent_access_cleared(&g_relay.access, module, sub);
        mutexUnlock(&g_lock);
    }
}

// ---- the linked consoles ----
//
// The group this console forms with others of the same broker (sync_group.h).
// PlayGuard keeps the list in group.json, behind the PIN; the agent publishes
// it as the console's card, reads the cards of the others, and brings the
// list in line with them: a console asked for that accepted becomes linked,
// one that left is dropped. It writes group.json for that only, PlayGuard open
// or not: the parent who asks on one console and accepts on the other comes
// back to the first with PlayGuard still on screen. PlayGuard reads the file
// again before each of its writes; the agent, for its part, writes only if the
// file is still the one it read (group_save). It tells PlayGuard what it sees
// in sync/group_view.json. Everything here runs on the
// loop's thread (the engine calls host_peer from sync_engine_step).
#define GROUP_EVERY_MS 60000ULL
#define GROUP_TOKENS   512
static SyncGroup      g_group;
static SyncGroupPeers g_peers;
static bool           g_group_news;         // a card came: the list is looked at now, not at the next minute
static bool           g_group_view_dirty;
static uint64_t       g_group_at;
static uint32_t       g_group_view_hash;    // the view last written (0: none)
static bool           g_group_newer_said, g_group_was_online;
static BlJTok         g_group_toks[GROUP_TOKENS];   // another console's state document
static char           g_group_text[SYNC_GROUP_FILE_MAX];
static bool           g_common_news;        // a member told something new: the common time is worked out now, not at the next minute
// The play-time settings the group keeps the same (sync_time.h; time_tick below).
static SyncTimeState  g_time_state;         // what this console last told or took, and its revision
static bool           g_time_state_read;
static bool           g_time_news;          // a member's card came, or PlayGuard saved: looked at now
static bool           g_time_asked;         // a console this one asked just accepted: this console's settings are the group's

// What this console tells of its play-time settings in its card (NULL: nothing yet).
static const SyncTime *time_told(void)
{
    return g_time_state.known && sync_group_active(&g_group) ? &g_time_state.last : NULL;
}

static void group_self(char id[SYNC_ID_LEN + 1])
{
    sync_conf_device_id(&g_conf, id);
}

static unsigned group_linked(const SyncGroup *g)
{
    unsigned n = 0;
    for (size_t i = 0; i < g->n_members; i++) n += g->members[i].state == SyncMember_Linked ? 1u : 0u;
    return n;
}

// This console's card: the group as group.json last said it, the console's name and model.
static size_t host_group(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    SyncDevice dev;
    host_device(NULL, &dev);
    const SyncTime *time = time_told();
    const size_t n = sync_group_card_build(&g_group, dev.nickname, console_model_name(dev.model), time, out, cap);
    ALOG(BL_LOG_VERBOSE, "group", "card built: %u B, group %s, %u member(s), play-time settings %s (revision %u)", (unsigned)n,
         g_group.id[0] ? "set" : "none", (unsigned)g_group.n_members, time ? "told" : "not told", (unsigned)(time ? time->rev : 0));
    return n;
}

static void ga_peer(const char *console, SyncPeerDoc what, const char *payload, size_t len);
static void ga_members(uint64_t now);
static void people_read(bool alone);
static void people_peer(const char *console, const char *payload, size_t len);
static uint32_t group_hash(const char *s, size_t n);

// What another console published: its card (every console's), and for the
// linked ones their state, their availability and their play time.
static void host_peer(void *ctx, const char *console, SyncPeerDoc what, const char *payload, size_t len)
{
    (void)ctx;
    char self[SYNC_ID_LEN + 1];
    group_self(self);
    bool changed = false;
    switch (what) {
    case SyncPeerDoc_Group:
        changed = sync_group_peers_card(&g_peers, &g_group, self, console, payload, len);
        if (changed) {
            const SyncGroupPeer *q = sync_group_peer(&g_peers, console);
            g_group_news = true;
            ALOG(BL_LOG_DEBUG, "group", "card of console ..%s: %s, group %s, %u member(s); it is \"%s\" to this console", SYNC_GROUP_TAIL(console),
                 !q ? "gone from the broker" : q->card ? "read" : "not readable (cleared, or a newer version's)", q && q->card && q->group.id[0] ? "set" : "none",
                 (unsigned)(q && q->card ? q->group.n_members : 0), sync_peer_status_name(sync_group_status(&g_group, self, &g_peers, console)));
            if (sync_group_member(&g_group, console)) {   // its settings may differ from ours
                g_common_news = true;
                g_time_news = true;
            }
        } else {
            ALOG(BL_LOG_VERBOSE, "group", "card of console ..%s: nothing new (%u B)", SYNC_GROUP_TAIL(console), (unsigned)len);
        }
        break;
    case SyncPeerDoc_Availability:
        changed = sync_group_peers_availability(&g_peers, &g_group, self, console, payload, len, bl_now_ms());
        if (changed) {
            const SyncGroupPeer *q = sync_group_peer(&g_peers, console);
            ALOG(BL_LOG_INFO, "group", "linked console ..%s is %s", SYNC_GROUP_TAIL(console), q && q->online == 1 ? "online" : q && q->online == 0 ? "offline" : "of unknown availability");
            g_common_news = true;
        }
        break;
    case SyncPeerDoc_State:
        changed = sync_group_peers_state(&g_peers, &g_group, self, console, payload, len, g_group_toks, GROUP_TOKENS, bl_now_ms());
        if (changed) {
            const SyncGroupPeer *q = sync_group_peer(&g_peers, console);
            g_common_news = true;
            if (q && q->state_ok)
                ALOG(BL_LOG_DEBUG, "group", "linked console ..%s on %s: %d min played, limit %d, %d left (play log %d min)", SYNC_GROUP_TAIL(console),
                     q->local_date[0] ? q->local_date : "an unknown day", (int)q->used_min, (int)q->limit_today_min, (int)q->remaining_min, (int)q->activity_min);
            else
                ALOG(BL_LOG_WARN, "group", "state of linked console ..%s not readable (%u B): its play time is not known", SYNC_GROUP_TAIL(console), (unsigned)len);
        } else {
            ALOG(BL_LOG_VERBOSE, "group", "state of console ..%s: %s (%u B)", SYNC_GROUP_TAIL(console), sync_group_member(&g_group, console) ? "nothing new" : "not a member, ignored", (unsigned)len);
        }
        break;
    case SyncPeerDoc_People:
        people_peer(console, payload, len);
        break;
    default:   // its play time, what it asks and what it answers
        ga_peer(console, what, payload, len);
        break;
    }
    if (changed) g_group_view_dirty = true;
}


// ---- the time the linked consoles share ----
//
// What the day's limit, the group's, leaves this console today (sync_common.h): worked out
// with the rules, every minute and as soon as a linked console tells something
// new, handed to them as today's ceiling, published for Home Assistant
// (`<base>/playguard/common`) and written for PlayGuard (sync/common.json).
// The record (sync/common_state.txt) carries what was known across a restart
// and a day without the broker.
#define COMMON_NEWS_EVERY_MS 5000ULL              // a member's news works the time out again, no more often than this
#define COMMON_SAVE_EVERY_MS (5 * 60 * 1000ULL)   // the record, when only the others' time moved
static SyncCommonState g_common_state;
static bool            g_common_state_read;
static bool            g_common_state_dirty;
static uint64_t        g_common_saved_at;
static SyncCommonPlan  g_common;                  // the last plan (zeroed: off)
static char            g_common_date[11];         // the day it is of
static bool            g_common_link;
static uint64_t        g_common_link_at;          // since when the broker is joined, or not; moved when the members change
static uint32_t        g_common_ids;              // the linked members the last plan was for
static uint32_t        g_common_doc_hash;         // sync/common.json as last written (0: none)
static bool            g_common_cleaned, g_common_unruled_said, g_common_newer_said;

static uint32_t group_hash(const char *s, size_t n);

static size_t host_common(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    const size_t n = sync_common_build(&g_common, &g_group, g_common_date, out, cap);
    ALOG(BL_LOG_VERBOSE, "common", "document built: %u B, %s", (unsigned)n, sync_common_status_name(g_common.status));
    return n;
}

static void common_state_save(uint64_t now)
{
    g_common_state_dirty = false;
    g_common_saved_at = now ? now : 1;
    if (!g_common_state.date[0]) {   // no common time: nothing is kept
        if (remove(COMMON_STATE) == 0) ALOG(BL_LOG_DEBUG, "common", "no common time any more: the record is removed");
        return;
    }
    char out[SYNC_COMMON_STATE_MAX];
    const size_t n = sync_common_state_write(&g_common_state, out, sizeof(out));
    if (!n) {
        if (!g_common_newer_said) ALOG(BL_LOG_WARN, "common", "the record is of a newer version or does not fit: kept in memory only, a restart forgets it");
        g_common_newer_said = true;
        return;
    }
    if (!write_file(COMMON_STATE, out, n)) ALOG(BL_LOG_ERROR, "common", "the record could not be saved (%u B): a restart without the broker would give the offline buffer again", (unsigned)n);
    else ALOG(BL_LOG_DEBUG, "common", "record saved (%u B): others %d min, lost at %d min", (unsigned)n, (int)g_common_state.others_min, (int)g_common_state.lost_at_min);
}

// sync/common.json for PlayGuard, when what it says changed; gone with the common time.
static void common_view_save(void)
{
    if (g_common.status == SyncCommon_Off) {
        if (g_common_doc_hash || !g_common_cleaned) {
            if (remove(COMMON_JSON) == 0) ALOG(BL_LOG_DEBUG, "common", "no common time: its document for PlayGuard is removed");
            g_common_cleaned = true;
        }
        g_common_doc_hash = 0;
        return;
    }
    static char doc[SYNC_COMMON_DOC_MAX];
    const size_t n = sync_common_build(&g_common, &g_group, g_common_date, doc, sizeof(doc));
    if (!n) {
        ALOG(BL_LOG_ERROR, "common", "the document does not fit %u B: not written", (unsigned)sizeof(doc));
        return;
    }
    const uint32_t h = group_hash(doc, n);
    if (h == g_common_doc_hash) return;
    if (write_file(COMMON_JSON, doc, n)) g_common_doc_hash = h;
}

// The common time for these readings: `g_common` and the record brought up to
// date, the document published and written when it changed. `r`: rules.json as
// just read; what the group shares today is its limit of the day (`weekday`,
// -1 not known), the parent's, which the group keeps the same on its consoles
// (time_tick). Without it (no file, the rules off, no limit that day) there is
// no common time. `in` (may be NULL) gets today's ceiling.
static void common_tick(uint64_t now, const char *date, int weekday, bool spent_ok, uint32_t spent_s, const SyncRules *r, SyncRulesInput *in)
{
    g_common_news = false;
    const bool ruled = r && r->valid && r->active;
    // The day's limit: this console's, and the lower one a linked console tells
    // while this one has not taken the group's settings yet.
    bool limit_ok = false, limit_differs = false;
    uint16_t limit_min = 0;
    if (ruled && weekday >= 0 && weekday < 7 && sync_group_active(&g_group)) {
        uint16_t own = r->nominal[weekday] < SYNC_TIME_NOLIMIT ? r->nominal[weekday] : SYNC_TIME_NOLIMIT;
        uint16_t low = own;
        for (size_t i = 0; i < g_group.n_members; i++) {
            if (g_group.members[i].state != SyncMember_Linked) continue;
            const SyncGroupPeer *q = sync_group_peer(&g_peers, g_group.members[i].id);
            if (!q || !q->card || strcmp(q->group.id, g_group.id) || !q->group.time.set) continue;
            if (g_time_state.known && q->group.time.rev < g_time_state.last.rev) continue;   // it has not taken ours yet: ours is the last
            const uint16_t theirs = q->group.time.days[weekday];
            if (theirs == own) continue;
            limit_differs = true;
            if (theirs < low) low = theirs;
            ALOG(BL_LOG_VERBOSE, "common", "console ..%s tells %u min for today at revision %u, this console %u at revision %u: the lower holds meanwhile",
                 SYNC_GROUP_TAIL(q->id), (unsigned)theirs, (unsigned)q->group.time.rev, (unsigned)own, (unsigned)(g_time_state.known ? g_time_state.last.rev : 0));
        }
        limit_ok = low < SYNC_TIME_NOLIMIT;
        limit_min = low;
    }
    if (!g_common_state_read) {
        char text[SYNC_COMMON_STATE_MAX];
        const size_t m = read_file(COMMON_STATE, text, sizeof(text));
        sync_common_state_parse(&g_common_state, m ? text : "", m);
        g_common_state_read = true;
        ALOG(BL_LOG_DEBUG, "common", "record read (%u B): %s, others %d min, lost at %d min", (unsigned)m, g_common_state.date[0] ? "of a day" : "none",
             (int)g_common_state.others_min, (int)g_common_state.lost_at_min);
    }
    const bool link = g_engine_on && sync_engine_online(&g_engine);
    char ids[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
    const size_t n_ids = sync_group_followed(&g_group, ids);
    const uint32_t ids_hash = n_ids ? group_hash((const char *)ids, n_ids * sizeof(ids[0])) : 0;
    if (link != g_common_link || !g_common_link_at) {
        if (g_common_link_at && n_ids)
            ALOG(BL_LOG_INFO, "common", "%s", link ? "the broker is back: the common time is worked out again once the linked consoles have told theirs"
                                                    : "the broker is lost: this console keeps what it knew, then its offline buffer");
        g_common_link = link;
        g_common_link_at = now ? now : 1;
    } else if (ids_hash != g_common_ids && link) {
        // Another set of members: theirs has to come before it counts.
        ALOG(BL_LOG_DEBUG, "common", "the linked consoles changed (%u now): waiting for what they tell", (unsigned)n_ids);
        g_common_link_at = now ? now : 1;
    }
    g_common_ids = ids_hash;

    SyncCommonInput ci;
    memset(&ci, 0, sizeof(ci));
    ci.group = &g_group;
    ci.peers = &g_peers;
    ci.limit_ok = limit_ok;
    ci.limit_min = limit_min;
    ci.limit_differs = limit_differs;
    ci.date = date;
    ci.spent_ok = spent_ok;
    ci.spent_s = spent_s;
    ci.link = link;
    ci.link_at_ms = g_common_link_at;
    ci.now_ms = now;
    const SyncCommonState before = g_common_state;
    SyncCommonPlan plan;
    const bool record_changed = sync_common_plan(&ci, &g_common_state, &plan);
    if (sync_group_active(&g_group) && !ruled) {
        // The day's limit is rules.json's: without it nothing is shared, and nothing lowered.
        if (!g_common_unruled_said)
            ALOG(BL_LOG_WARN, "common", "this console is linked but rules.json is %s: the limit of the day is not known, no common time until it is",
                 r && r->valid ? "off" : "absent or not readable");
        g_common_unruled_said = true;
    } else {
        g_common_unruled_said = false;
    }
    ALOG(BL_LOG_VERBOSE, "common", "readings: day %s, own count %s (%u s), broker %s for %llu s, %u linked console(s)", date && date[0] ? "known" : "NOT known",
         spent_ok ? "known" : "not known", (unsigned)spent_s, link ? "joined" : "not joined", (unsigned long long)((now - g_common_link_at) / 1000), (unsigned)n_ids);
    for (size_t i = 0; i < plan.n_members; i++) {
        const SyncCommonMember *m = &plan.members[i];
        ALOG(BL_LOG_VERBOSE, "common", "console ..%s: %s, %s, told %d min, buffer %d min, counts for %d min", SYNC_GROUP_TAIL(m->id),
             m->online == 1 ? "online" : m->online == 0 ? "offline" : "availability not known", sync_common_how_name(m->how), (int)m->used_min,
             (int)m->buffer_min, (int)m->counted_min);
    }
    ALOG(BL_LOG_DEBUG, "common", "%s: the day's limit %u min, extra time today %u, offline buffer %u, reserved %u%s; own %d, others %d, limit %s%u min, %d left", sync_common_status_name(plan.status),
         (unsigned)plan.quota_min, (unsigned)plan.extra_min, (unsigned)plan.offline_cap_min, (unsigned)plan.reserved_min, plan.conflict ? " (the linked consoles tell different settings: the stricter)" : "",
         (int)plan.own_min, (int)plan.others_min, plan.apply ? "" : "not applied, ", (unsigned)plan.limit_min, (int)plan.left_min);

    // What changed, for the journal.
    if (plan.status != g_common.status) {
        const int lvl = plan.status == SyncCommon_Isolated || plan.status == SyncCommon_Degraded ? BL_LOG_WARN : BL_LOG_INFO;
        switch (plan.status) {
        case SyncCommon_Off:      ALOG(lvl, "common", "no common time any more (no linked console, or no limit today)"); break;
        case SyncCommon_Waiting:  ALOG(lvl, "common", "common time: waiting for what the linked consoles tell%s", plan.apply ? ", the last limit known today stays" : ", nothing is lowered"); break;
        case SyncCommon_Ok:       ALOG(lvl, "common", "common time: every linked console is heard"); break;
        case SyncCommon_Degraded: ALOG(lvl, "common", "common time: a linked console is away or told nothing of today, the time may be off"); break;
        case SyncCommon_Isolated: ALOG(lvl, "common", "common time: this console is alone, it may play %u min at most beyond what it had played (%d min)",
                                       (unsigned)plan.offline_cap_min, (int)g_common_state.lost_at_min); break;
        }
    }
    if (plan.conflict && !g_common.conflict)
        ALOG(BL_LOG_WARN, "common", "the linked consoles tell different settings (%s): the stricter ones apply meanwhile",
             limit_differs ? "the day's limit, until each has taken the group's" : "the group's own, changed on two consoles at once: until the group is saved again");
    for (size_t i = 0; i < plan.n_members; i++) {
        const SyncCommonMember *m = &plan.members[i];
        const SyncCommonMember *w = NULL;
        for (size_t k = 0; k < g_common.n_members; k++)
            if (!strcmp(g_common.members[k].id, m->id)) w = &g_common.members[k];
        if (w && w->how != SyncCommonHow_Away && m->how == SyncCommonHow_Away)
            ALOG(BL_LOG_WARN, "common", "linked console ..%s is lost: %d min set aside for it on top of the %d it told", SYNC_GROUP_TAIL(m->id), (int)m->buffer_min,
                 (int)(m->used_min > 0 ? m->used_min : 0));
        else if (w && w->how == SyncCommonHow_Away && m->how != SyncCommonHow_Away)
            ALOG(BL_LOG_INFO, "common", "linked console ..%s is back: its buffer returns to the group", SYNC_GROUP_TAIL(m->id));
    }
    if (plan.extra_min != g_common.extra_min && plan.status != SyncCommon_Off) {
        if (plan.extra_min)
            ALOG(BL_LOG_INFO, "common", "the group has %u min of extra time today (%u before), on top of the %u shared: counted once, whichever console plays it",
                 (unsigned)plan.extra_min, (unsigned)g_common.extra_min, (unsigned)plan.quota_min);
        else
            ALOG(BL_LOG_INFO, "common", "the group's extra time is over (%u min, of another day or taken back by a newer revision)", (unsigned)g_common.extra_min);
    }
    if (plan.apply && (!g_common.apply || plan.limit_min != g_common.limit_min))
        ALOG(BL_LOG_INFO, "common", "this console may play %u min today of the %u shared (%d counted elsewhere)", (unsigned)plan.limit_min,
             (unsigned)plan.quota_min + plan.extra_min, (int)plan.others_min);
    else if (!plan.apply && g_common.apply)
        ALOG(BL_LOG_INFO, "common", "the common time no longer holds this console's limit");

    // The record: at once for a new day, a link lost or found again and the first sum known; now and then for the others' minutes.
    if (record_changed) {
        g_common_state_dirty = true;
        if (strcmp(before.date, g_common_state.date) || before.lost_at_min != g_common_state.lost_at_min || before.others_min < 0 || !g_common_saved_at ||
            now - g_common_saved_at >= COMMON_SAVE_EVERY_MS)
            common_state_save(now);
    } else if (g_common_state_dirty && now - g_common_saved_at >= COMMON_SAVE_EVERY_MS) {
        common_state_save(now);
    }

    const bool news = memcmp(&plan, &g_common, sizeof(plan)) != 0 || strcmp(g_common_date, date ? date : "");
    g_common = plan;
    snprintf(g_common_date, sizeof(g_common_date), "%s", date ? date : "");
    if (news) {
        common_view_save();
        if (g_engine_on) sync_engine_common_changed(&g_engine);
    }
    if (in && plan.apply) {
        in->common_ok = true;
        in->common_min = plan.limit_min;
        in->common_extra_min = plan.extra_min;
    }
}

// The ceiling last worked out, for a reading between two ticks (an order's limits).
static void common_cached(SyncRulesInput *in, const char *date)
{
    if (!g_common.apply || !date || strcmp(g_common_date, date)) return;
    in->common_ok = true;
    in->common_min = g_common.limit_min;
    in->common_extra_min = g_common.extra_min;
}

static bool common_due(uint64_t now)
{
    return g_common_news && now - g_rules_at >= COMMON_NEWS_EVERY_MS;
}

static uint32_t group_hash(const char *s, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
    return h ? h : 1;
}

// sync/group_view.json, when what it says changed. With no group and no other
// console seen there is nothing to tell: the file goes.
static void group_view_save(const char *self)
{
    g_group_view_dirty = false;
    if (sync_group_empty(&g_group) && sync_group_peers_count(&g_peers) == 0) {
        if (g_group_view_hash) {
            remove(GROUP_VIEW);
            ALOG(BL_LOG_DEBUG, "group", "no group and no other console: the view is removed");
        }
        g_group_view_hash = 0;
        return;
    }
    static char view[SYNC_GROUP_FILE_MAX];
    const size_t n = sync_group_view_build(&g_group, self, &g_peers, time_told(), view, sizeof(view));
    if (!n) {
        ALOG(BL_LOG_WARN, "group", "the view does not fit %u B: not written", (unsigned)sizeof(view));
        return;
    }
    const uint32_t h = group_hash(view, n);
    if (h == g_group_view_hash) {
        ALOG(BL_LOG_VERBOSE, "group", "the view did not change (%u B)", (unsigned)n);
        return;
    }
    if (write_file(GROUP_VIEW, view, n)) g_group_view_hash = h;
}

// group.json after the cards changed the list. `read_hash`: the file as this
// turn read it (0: none). PlayGuard may have saved since (it does while it is
// open): the file is then left to it, and the cards are applied to what it
// wrote at the next turn.
typedef enum { GroupSave_Done, GroupSave_Failed, GroupSave_Changed } GroupSave;

static GroupSave group_save(const SyncGroup *g, uint32_t read_hash)
{
    const size_t was = read_file(GROUP_JSON, g_group_text, sizeof(g_group_text));
    if ((was ? group_hash(g_group_text, was) : 0) != read_hash) {
        ALOG(BL_LOG_DEBUG, "group", "group.json changed since it was read (%u B now): PlayGuard's write is kept, the cards are applied to it next", (unsigned)was);
        return GroupSave_Changed;
    }
    if (sync_group_empty(g)) {
        remove(GROUP_JSON);
        ALOG(BL_LOG_INFO, "group", "no member left: group.json removed");
        return GroupSave_Done;
    }
    static char text[SYNC_GROUP_FILE_MAX];
    size_t len = 0;
    if (!sync_group_rewrite(g_group_text, was, g, text, sizeof(text), &len)) {
        ALOG(BL_LOG_ERROR, "group", "group.json cannot be written again (%u B read): the list stays as it is", (unsigned)was);
        return GroupSave_Failed;
    }
    ALOG(BL_LOG_VERBOSE, "group", "group.json written again: %u B (%u B before)", (unsigned)len, (unsigned)was);
    return write_file(GROUP_JSON, text, len) ? GroupSave_Done : GroupSave_Failed;
}

static void group_tick(uint64_t now, bool app_front)
{
    if (!g_module_on || g_stopped || !GROUP_JSON[0]) return;
    const bool online = g_engine_on && sync_engine_online(&g_engine);
    if (g_group_was_online && !online && sync_group_peers_link_lost(&g_peers, now)) {
        g_group_view_dirty = true;
        ALOG(BL_LOG_DEBUG, "group", "the broker is gone: the other consoles' availability is not known any more");
    }
    if (g_group_was_online != online) g_common_news = true;   // the common time looks at it now
    g_group_was_online = online;
    // PlayGuard just closed: what it wrote is read now.
    static bool was_front;
    const bool closed = was_front && !app_front;
    was_front = app_front;
    const bool due = closed || !g_group_at || now - g_group_at >= GROUP_EVERY_MS;
    if (!due && !g_group_news && !g_group_view_dirty) return;
    char self[SYNC_ID_LEN + 1];
    group_self(self);
    if (due || g_group_news) {
        g_group_at = now ? now : 1;
        g_group_news = false;
        const SyncGroup was = g_group;
        const size_t n = read_file(GROUP_JSON, g_group_text, sizeof(g_group_text));
        const uint32_t read_hash = n ? group_hash(g_group_text, n) : 0;
        sync_group_parse(&g_group, g_group_text, n);
        if (g_group.newer && !g_group_newer_said)
            ALOG(BL_LOG_WARN, "group", "group.json is of a newer version (%u B): no group for this agent, the file is left alone", (unsigned)n);
        g_group_newer_said = g_group.newer;
        if (n && !g_group.valid && !g_group.newer) ALOG(BL_LOG_DEBUG, "group", "group.json not readable (%u B): no group", (unsigned)n);
        bool card_changed = memcmp(&was, &g_group, sizeof(was)) != 0;
        if (card_changed)
            ALOG(BL_LOG_INFO, "group", "group.json read: group %s, %u member(s) of which %u linked, offline buffer %u min, extra time %u min%s, revision %u, %u further categor%s kept the same",
                 g_group.id[0] ? "set" : "none", (unsigned)g_group.n_members, group_linked(&g_group), (unsigned)sync_group_offline_cap(&g_group),
                 (unsigned)g_group.extra_min, g_group.extra_min ? " for a day" : "", (unsigned)g_group.rev, (unsigned)g_group.n_sync, g_group.n_sync == 1 ? "y" : "ies");
        else
            ALOG(BL_LOG_VERBOSE, "group", "tick: group %s, %u member(s), %u console(s) seen on the broker", g_group.id[0] ? "set" : "none",
                 (unsigned)g_group.n_members, (unsigned)sync_group_peers_count(&g_peers));
        if (g_group.valid) {
            // PlayGuard open or not: what the other console answered shows on its screen without closing it.
            const SyncGroup read = g_group;
            SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
            const size_t n_ev = sync_group_settle(&g_group, self, &g_peers, ev);
            for (size_t i = 0; i < n_ev; i++) {
                switch (ev[i].kind) {
                case SyncGroupEvent_Linked:
                    ALOG(BL_LOG_INFO, "group", "console ..%s accepted: linked; this console asked, its play-time settings become the group's", SYNC_GROUP_TAIL(ev[i].console));
                    break;
                case SyncGroupEvent_Refused:   ALOG(BL_LOG_INFO, "group", "console ..%s refused the link: the request is dropped", SYNC_GROUP_TAIL(ev[i].console)); break;
                case SyncGroupEvent_Unlinked:  ALOG(BL_LOG_INFO, "group", "console ..%s left the group: unlinked here too", SYNC_GROUP_TAIL(ev[i].console)); break;
                case SyncGroupEvent_Forgotten: ALOG(BL_LOG_DEBUG, "group", "console ..%s has seen it was left: its entry is dropped", SYNC_GROUP_TAIL(ev[i].console)); break;
                case SyncGroupEvent_Settings:  ALOG(BL_LOG_INFO, "group", "the group's settings taken from console ..%s: offline buffer %u min, revision %u", SYNC_GROUP_TAIL(ev[i].console),
                                                    (unsigned)sync_group_offline_cap(&g_group), (unsigned)g_group.rev); break;
                case SyncGroupEvent_Dissolved: ALOG(BL_LOG_INFO, "group", "the group is over: this console is linked to none");
                    g_group_news = true;   // what goes with the group goes at the next turn
                    break;
                }
            }
            const GroupSave saved = n_ev ? group_save(&g_group, read_hash) : GroupSave_Done;
            if (n_ev) ALOG(BL_LOG_DEBUG, "group", "%u change(s) from the cards%s: %s", (unsigned)n_ev, app_front ? ", PlayGuard open" : "",
                           saved == GroupSave_Done ? "saved" : saved == GroupSave_Changed ? "not saved, the file changed meanwhile" : "not saved");
            if (saved == GroupSave_Changed) {
                g_group = read;
                g_group_news = true;   // read again at the next turn, with what PlayGuard wrote
            } else if (saved == GroupSave_Failed) {
                g_group = read;   // tried again at the next tick
                ALOG(BL_LOG_WARN, "group", "the list could not be saved: %u change(s) tried again later", (unsigned)n_ev);
            } else if (n_ev) {
                card_changed = true;
                // The console that asked gives its settings to the one that joins (time_tick);
                // a refusal is told in PlayGuard's view.
                for (size_t i = 0; i < n_ev; i++) {
                    if (ev[i].kind == SyncGroupEvent_Linked) g_time_asked = true;
                    if (ev[i].kind == SyncGroupEvent_Refused) sync_group_peers_refused(&g_peers, ev[i].console);
                }
            }
        }
        // Unlinked: what that console told of its day is not kept.
        if (sync_group_peers_prune(&g_peers, &g_group)) ALOG(BL_LOG_DEBUG, "group", "what a console no longer linked had told is erased");
        ga_members(now);
        // Alone for sure: no group.json, or one that says no group.
        people_read(!g_group.id[0] && (n == 0 || g_group.valid));
        if (card_changed) g_common_news = true;   // other settings, a member more or less: the common time is worked out now
        if (card_changed || closed) g_time_news = true;   // and the play-time settings looked at
        if (card_changed && g_engine_on) sync_engine_group_changed(&g_engine);
        if (g_engine_on) {
            char ids[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
            const size_t n_ids = sync_group_followed(&g_group, ids);
            sync_engine_group_follow(&g_engine, (const char (*)[SYNC_ID_LEN + 1])ids, n_ids);
        }
        g_group_view_dirty = true;
    }
    if (g_group_view_dirty) group_view_save(self);
}

// ---- who plays on the linked consoles (sync_people.h) ----
// PlayGuard writes people.json behind the PIN; the agent publishes it, takes a
// linked console's when it is newer, keeps nothing of a console no longer
// linked, and removes it with the group. Everything here runs on the main
// thread.
static SyncPeople g_people, g_people_theirs;
static BlJTok     g_people_toks[SYNC_PEOPLE_TOKENS];
static char       g_people_text[SYNC_PEOPLE_FILE_MAX];   // the file as last read
static size_t     g_people_len;
static uint32_t   g_people_hash;   // of the text published (0: none)
static bool       g_people_newer_said;

static size_t host_people(void *ctx, char *out, size_t cap)
{
    (void)ctx;
    if (!g_people.valid || g_people_len > cap) return 0;
    memcpy(out, g_people_text, g_people_len);
    return g_people_len;
}

// The engine publishes it again when the text changed.
static void people_changed(void)
{
    const uint32_t h = g_people.valid ? group_hash(g_people_text, g_people_len) : 0;
    if (h == g_people_hash) return;
    g_people_hash = h;
    if (g_engine_on) sync_engine_people_changed(&g_engine);
}

// Takes out the accounts of the consoles this one unlinked. A console that is
// not a member yet (three consoles, each pair confirmed in turn) keeps its own.
static bool people_forget_left(SyncPeople *p)
{
    bool changed = false;
    for (size_t i = 0; i < g_group.n_members; i++)
        if (g_group.members[i].state == SyncMember_Left && sync_people_forget(p, g_group.members[i].id)) changed = true;
    return changed;
}

// Writes `p` over the file, keeping what this version does not know of `from`.
static void people_write(const SyncPeople *p, const char *from, size_t from_len)
{
    static char text[SYNC_PEOPLE_FILE_MAX];
    size_t len = 0;
    if (!sync_people_rewrite(from, from_len, p, g_people_toks, SYNC_PEOPLE_TOKENS, text, sizeof(text), &len)) {
        ALOG(BL_LOG_ERROR, "group", "people.json cannot be written again (%u B read): left as it is", (unsigned)from_len);
        return;
    }
    if (!write_file(PEOPLE_JSON, text, len)) {
        ALOG(BL_LOG_WARN, "group", "people.json could not be saved (%u B): tried again later", (unsigned)len);
        return;
    }
    memcpy(g_people_text, text, len);
    g_people_len = len;
    g_people = *p;
    ALOG(BL_LOG_VERBOSE, "group", "people.json written: %u B, %u person(s), %u account(s), revision %u", (unsigned)len,
         (unsigned)p->n_people, (unsigned)p->n_accounts, (unsigned)p->rev);
}

static void people_remove(const char *why)
{
    if (remove(PEOPLE_JSON) == 0) ALOG(BL_LOG_INFO, "group", "people.json removed: %s", why);
    sync_people_clear(&g_people);
    g_people_len = 0;
}

// With each look at the group: the file as PlayGuard left it.
static void people_read(bool alone)
{
    if (g_group.newer) return;   // not ours to judge
    if (!g_group.id[0]) {
        if (!alone) return;   // group.json not readable this time: the table waits
        people_remove("this console is in no group");
        people_changed();
        return;
    }
    g_people_len = read_file(PEOPLE_JSON, g_people_text, sizeof(g_people_text));
    sync_people_parse(&g_people, g_people_text, g_people_len, g_people_toks, SYNC_PEOPLE_TOKENS);
    if (g_people.newer && !g_people_newer_said)
        ALOG(BL_LOG_WARN, "group", "people.json is of a newer version (%u B): left alone", (unsigned)g_people_len);
    g_people_newer_said = g_people.newer;
    if (g_people.valid && strcmp(g_people.group, g_group.id)) {
        people_remove("it belongs to another group");
    } else if (g_people.valid) {
        g_people_theirs = g_people;
        if (people_forget_left(&g_people_theirs)) {
            ALOG(BL_LOG_INFO, "group", "the accounts of an unlinked console are taken out of who plays");
            people_write(&g_people_theirs, g_people_text, g_people_len);
        } else {
            ALOG(BL_LOG_VERBOSE, "group", "who plays: %u person(s), %u account(s), revision %u", (unsigned)g_people.n_people,
                 (unsigned)g_people.n_accounts, (unsigned)g_people.rev);
        }
    } else if (g_people_len) {
        ALOG(BL_LOG_DEBUG, "group", "people.json not usable (%u B)", (unsigned)g_people_len);
    }
    people_changed();
}

// A linked console's table: taken when it is newer than this console's.
static void people_peer(const char *console, const char *payload, size_t len)
{
    const SyncGroupMember *m = sync_group_member(&g_group, console);
    if (!m || m->state != SyncMember_Linked || !len || len > SYNC_PEOPLE_FILE_MAX) {
        ALOG(BL_LOG_VERBOSE, "group", "who plays of console ..%s: not taken (%u B)", SYNC_GROUP_TAIL(console), (unsigned)len);
        return;
    }
    // The file as it is now: PlayGuard may have saved since the last look.
    g_people_len = read_file(PEOPLE_JSON, g_people_text, sizeof(g_people_text));
    sync_people_parse(&g_people, g_people_text, g_people_len, g_people_toks, SYNC_PEOPLE_TOKENS);
    sync_people_parse(&g_people_theirs, payload, len, g_people_toks, SYNC_PEOPLE_TOKENS);
    if (!sync_people_takes(&g_people, &g_people_theirs, g_group.id)) {
        ALOG(BL_LOG_VERBOSE, "group", "who plays of console ..%s: revision %u, ours %u is kept", SYNC_GROUP_TAIL(console),
             (unsigned)g_people_theirs.rev, (unsigned)g_people.rev);
        return;
    }
    ALOG(BL_LOG_INFO, "group", "who plays taken from console ..%s: revision %u, %u person(s)", SYNC_GROUP_TAIL(console),
         (unsigned)g_people_theirs.rev, (unsigned)g_people_theirs.n_people);
    people_forget_left(&g_people_theirs);
    people_write(&g_people_theirs, payload, len);
    people_changed();
}

// An order from the broker for the group (sync_group_order): the offline
// buffer, or extra time for the whole group today. (What the group shares in a
// day is the day's limit: a limit order, on any console, sets it for all.) The
// agent writes group.json as a new revision, which the other consoles take
// from this one's card as they take PlayGuard's; the list is read again at
// the next turn (the card, the view, the common time and the limit follow).
// Nothing is written when the file changed since it was read (PlayGuard
// saved): the order is told busy and tried again by its sender.
// Whether extra time given to this console goes to its group
// (sync_group_takes_bonus), from the files as they are now.
static bool bonus_is_the_groups(void)
{
    if (!GROUP_JSON[0] || !RULES_JSON[0]) return false;
    size_t n = read_file(GROUP_JSON, g_group_text, sizeof(g_group_text));
    SyncGroup g;
    sync_group_parse(&g, g_group_text, n);
    if (!sync_group_active(&g)) {
        ALOG(BL_LOG_VERBOSE, "group", "extra time: this console is linked to none, it is its own");
        return false;
    }
    char today[11];
    int wd = -1;
    today_text(today, &wd);
    n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    const uint16_t limit = r.valid && r.active && wd >= 0 && wd < 7 && r.nominal[wd] < SYNC_TIME_NOLIMIT ? r.nominal[wd] : SYNC_TIME_NOLIMIT;
    const bool stopped = today[0] && g_records.extra_weekday == wd && !strcmp(g_records.extra_date, today) && g_records.extra_value < g_records.extra_base;
    const bool groups = sync_group_takes_bonus(&g, limit, g_records.console_lock, stopped);
    ALOG(BL_LOG_DEBUG, "group", "extra time: day limit %u min%s%s: %s", (unsigned)limit, g_records.console_lock ? ", console locked" : "",
         stopped ? ", stopped for today here" : "", groups ? "for the group" : "this console's own");
    return groups;
}

static void group_order(const SyncIntent *in, const char *entity, bool limit_checked, bool *ask, SyncOutcome *out);

static void exec_group(const SyncIntent *in, const char *entity, bool limit_checked, SyncOutcome *out)
{
    group_order(in, entity, limit_checked, NULL, out);
}

// Whether the parent has something to answer: false when `out` already says
// what comes of the order (refused, or the group is already so). Nothing is written.
static bool group_needs_answer(const SyncIntent *in, const char *entity, bool converted, SyncOutcome *out)
{
    bool ask = false;
    group_order(in, entity, converted, &ask, out);
    return ask;
}

// The order applied to group.json; with `ask`, only tried: *ask says that it
// would change the group.
static void group_order(const SyncIntent *in, const char *entity, bool limit_checked, bool *ask, SyncOutcome *out)
{
    out->applied = false;
    out->source = "remote_group";
    if (!GROUP_JSON[0]) {
        ALOG(BL_LOG_DEBUG, "group", "order %.40s: no group.json path on this console", entity);
        out->reason = SyncReason_NoGroup;
        return;
    }
    const size_t n = read_file(GROUP_JSON, g_group_text, sizeof(g_group_text));
    const uint32_t read_hash = n ? group_hash(g_group_text, n) : 0;
    SyncGroup g;
    sync_group_parse(&g, g_group_text, n);
    char today[11];
    today_text(today, NULL);
    const SyncGroup was = g;
    bool changed = false;
    ALOG(BL_LOG_VERBOSE, "group", "order %.40s: group.json read (%u B), group %s, revision %u, %u linked, day %s", entity, (unsigned)n,
         g.id[0] ? "set" : "none", (unsigned)g.rev, group_linked(&g), today[0] ? "known" : "NOT known");
    // Extra time is added to what the group shares today: a day without a limit has nothing to add to.
    out->reason = !limit_checked && in->kind == SyncIntent_GroupBonusTime && sync_group_active(&g) && g_common.status == SyncCommon_Off
                      ? SyncReason_NoCommonLimit
                      : sync_group_order(&g, in, today, &changed);
    if (out->reason != SyncReason_None) {
        // Refused on what is not there or not known: nothing was written, nobody's limit moves.
        const int lvl = out->reason == SyncReason_Unsupported || out->reason == SyncReason_ClockUnknown ? BL_LOG_WARN : BL_LOG_INFO;
        ALOG(lvl, "group", "order %.40s (%u min) refused: %s%s", entity, (unsigned)in->minutes, sync_reason_name(out->reason),
             out->reason == SyncReason_NoGroup        ? " (this console is linked to none: linking is done on the consoles)"
             : out->reason == SyncReason_Unsupported  ? " (group.json is of a newer version, left alone)"
             : out->reason == SyncReason_ClockUnknown ? " (the day cannot be told: extra time is for a day)"
             : out->reason == SyncReason_NoCommonLimit ? " (today has no limit the group shares: nothing to add to)"
             : "");
        return;
    }
    out->applied = true;
    if (!changed) {
        ALOG(BL_LOG_DEBUG, "group", "order %.40s: already so (%u min), nothing written, revision %u stays", entity, (unsigned)in->minutes, (unsigned)g.rev);
        return;
    }
    if (ask) {
        out->applied = false;
        *ask = true;
        return;
    }
    const GroupSave saved = group_save(&g, read_hash);
    if (saved != GroupSave_Done) {
        out->applied = false;
        out->reason = SyncReason_Busy;
        if (saved == GroupSave_Failed)
            ALOG(BL_LOG_ERROR, "group", "order %.40s: group.json could not be written, the group stays at revision %u", entity, (unsigned)was.rev);
        else
            ALOG(BL_LOG_WARN, "group", "order %.40s: group.json changed while it was read (PlayGuard saved): not written, to be sent again", entity);
        return;
    }
    out->changed = true;
    switch (in->kind) {
    case SyncIntent_GroupOfflineCap:
        ALOG(BL_LOG_INFO, "group", "offline buffer set to %u min by an order (was %u%s), revision %u", (unsigned)sync_group_offline_cap(&g),
             (unsigned)sync_group_offline_cap(&was), was.cap_set ? "" : ", the default", (unsigned)g.rev);
        break;
    default:
        ALOG(BL_LOG_INFO, "group", "%u min of extra time given to the group by an order: %u min today, revision %u", (unsigned)in->minutes,
             (unsigned)sync_group_extra(&g, today), (unsigned)g.rev);
        break;
    }
    ALOG(BL_LOG_DEBUG, "group", "the other linked consoles take revision %u from this console's card; the list is read again now", (unsigned)g.rev);
    // The next turn reads the file: the card, the view, the common time and this console's limit follow at once.
    g_group_at = 0;
    g_rules_at = 0;
}

// ---- the play time the linked consoles give each other (sync_group_activity.h) ----
// For each linked console: its finished days, today's activity and its names
// are read from the broker and put away in sync/peers/<console>/; what the
// broker no longer has is asked for, as far back as PlayGuard chose
// (group_history.json), and this console answers the same request from
// PlayGuard's dated history. Unlinking, or choosing to keep nothing, erases
// what was kept. Everything here runs on the main thread.
#define GA_TODAY_EVERY_MS 300000ULL   // today's activity of another console: on the card every five minutes at most
#define GA_SENDS_A_TURN   2           // days answered a turn of the loop: a few a second, the game is not slowed
static SyncGaWork    g_ga_work;
static SyncGaStore   g_ga_stores[SYNC_GROUP_MEMBERS_MAX];
static bool          g_ga_peer_online[SYNC_GROUP_MEMBERS_MAX];
static SyncGaSend    g_ga_sends[SYNC_GROUP_MEMBERS_MAX];
static uint32_t      g_ga_refused[SYNC_GROUP_MEMBERS_MAX];   // the request last said no to, by slot of g_ga_sends
static SyncGaChoices g_ga_choices;
static char          g_ga_clear[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];   // requests to take off the broker
static char          g_ga_msg[SYNC_GA_MSG_MAX + 1];
static bool          g_ga_was_online, g_ga_swept, g_ga_newer_said;

static bool ga_linked(const char *console)
{
    const SyncGroupMember *m = sync_group_member(&g_group, console);
    return m && m->state == SyncMember_Linked;
}

static SyncGaStore *ga_store(const char *console)
{
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        if (g_ga_stores[i].dir[0] && !strcmp(g_ga_stores[i].console, console)) return &g_ga_stores[i];
    return NULL;
}

static void ga_clear_later(const char *console)
{
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        if (!g_ga_clear[i][0] || !strcmp(g_ga_clear[i], console)) {
            snprintf(g_ga_clear[i], sizeof(g_ga_clear[i]), "%s", console);
            return;
        }
}

// Nothing is kept of `console` any more: its folder, its request on the broker, the answer it was sent.
static void ga_forget(const char *console, const char *why)
{
    SyncGaStore *s = ga_store(console);
    const bool had = sync_ga_store_erase(PEERS_DIR, console);
    if (s || had) ALOG(BL_LOG_INFO, "gact", "console ..%s: %s, what it gave of its play time is erased", SYNC_GROUP_TAIL(console), why);
    if (s) {
        memset(s, 0, sizeof(*s));
        ga_clear_later(console);
    }
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        if (!strcmp(g_ga_sends[i].console, console)) {
            if (g_ga_sends[i].active) ALOG(BL_LOG_DEBUG, "gact", "the answer to console ..%s stops at %u day(s) of %u", SYNC_GROUP_TAIL(console), (unsigned)g_ga_sends[i].n, (unsigned)g_ga_sends[i].of);
            memset(&g_ga_sends[i], 0, sizeof(g_ga_sends[i]));
            g_ga_refused[i] = 0;
        }
}

// The list of linked consoles was read: the stores follow it, and PlayGuard's choice.
static void ga_members(uint64_t now)
{
    const size_t n = read_file(GROUP_HISTORY, g_group_text, sizeof(g_group_text));
    sync_ga_choices_parse(&g_ga_choices, g_group_text, n);
    if (g_ga_choices.newer && !g_ga_newer_said)
        ALOG(BL_LOG_WARN, "gact", "group_history.json is of a newer version (%u B): the days of the broker only, the file is left alone", (unsigned)n);
    g_ga_newer_said = g_ga_choices.newer;
    // Folders of consoles no longer linked, left by an agent that was stopped meanwhile.
    if (!g_ga_swept) {
        g_ga_swept = true;
        DIR *d = opendir(PEERS_DIR);
        char stale[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
        size_t n_stale = 0;
        for (struct dirent *e; d && (e = readdir(d));)
            if (sync_group_console_ok(e->d_name) && !ga_linked(e->d_name) && n_stale < SYNC_GROUP_MEMBERS_MAX) memcpy(stale[n_stale++], e->d_name, SYNC_ID_LEN + 1);
        if (d) closedir(d);
        for (size_t i = 0; i < n_stale; i++) ga_forget(stale[i], "no longer linked");
    }
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        if (g_ga_stores[i].dir[0] && !ga_linked(g_ga_stores[i].console)) {
            char id[SYNC_ID_LEN + 1];
            memcpy(id, g_ga_stores[i].console, sizeof(id));
            ga_forget(id, "unlinked");
        }
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
        if (g_ga_sends[i].console[0] && !ga_linked(g_ga_sends[i].console)) {
            memset(&g_ga_sends[i], 0, sizeof(g_ga_sends[i]));
            g_ga_refused[i] = 0;
        }
    for (size_t m = 0; m < g_group.n_members; m++) {
        const char *id = g_group.members[m].id;
        if (g_group.members[m].state != SyncMember_Linked) continue;
        char from[11];
        const SyncGaMode mode = sync_ga_choice(&g_ga_choices, id, from);
        SyncGaStore *s = ga_store(id);
        if (mode == SyncGaMode_None) {
            ga_forget(id, "PlayGuard keeps nothing of it");
            continue;
        }
        if (!s) {
            for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX && !s; i++)
                if (!g_ga_stores[i].dir[0]) s = &g_ga_stores[i];
            if (!s) continue;
            sync_ga_store_open(s, PEERS_DIR, id, now);
            g_ga_peer_online[s - g_ga_stores] = false;
            ALOG(BL_LOG_INFO, "gact", "console ..%s: its play time is taken (%s%s%s), %u day(s) held", SYNC_GROUP_TAIL(id), sync_ga_mode_name(mode), from[0] ? " " : "", from,
                 (unsigned)sync_ga_index_days(&s->index));
        }
        // Keeping less erases what is older.
        if (sync_ga_store_trim(s, &g_ga_work, mode == SyncGaMode_From ? from : ""))
            ALOG(BL_LOG_DEBUG, "gact", "console ..%s: kept from %s", SYNC_GROUP_TAIL(id), mode == SyncGaMode_From ? from : "as far back as it goes");
    }
}

// What a linked console published of its play time, asked, or answered.
static void ga_peer(const char *console, SyncPeerDoc what, const char *payload, size_t len)
{
    if (!ga_linked(console)) {
        ALOG(BL_LOG_VERBOSE, "gact", "a document of console ..%s that is not linked: passed over (%u B)", SYNC_GROUP_TAIL(console), (unsigned)len);
        return;
    }
    const uint64_t now = bl_now_ms();
    if (what == SyncPeerDoc_Want) {
        size_t slot = SYNC_GROUP_MEMBERS_MAX;
        for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++)
            if (!strcmp(g_ga_sends[i].console, console)) slot = i;
        for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX && slot == SYNC_GROUP_MEMBERS_MAX; i++)
            if (!g_ga_sends[i].console[0]) slot = i;
        if (slot == SYNC_GROUP_MEMBERS_MAX) return;
        SyncGaSend *send = &g_ga_sends[slot];
        SyncGaWant want;
        if (!len) {
            if (send->active) ALOG(BL_LOG_INFO, "gact", "console ..%s took its request back: the answer stops at %u day(s) of %u", SYNC_GROUP_TAIL(console), (unsigned)send->n, (unsigned)send->of);
            send->active = false;
            return;
        }
        if (!sync_ga_want_parse(&want, payload, len)) {
            ALOG(BL_LOG_WARN, "gact", "the request of console ..%s is not one this version reads (%u B): not answered", SYNC_GROUP_TAIL(console), (unsigned)len);
            return;
        }
        if (!g_conf.publish_activity) {
            // Play time is not published by this console: it does not leave it this way either.
            snprintf(send->console, sizeof(send->console), "%s", console);
            if (g_ga_refused[slot] == want.seq) return;
            char sub[48];
            snprintf(sub, sizeof(sub), "%.8s/" SYNC_GA_DAYS_TOPIC, console);
            const size_t n = sync_ga_send_refuse(want.seq, g_ga_msg, sizeof(g_ga_msg));
            if (n && sync_engine_publish(&g_engine, sub, g_ga_msg, n, false) == 0) g_ga_refused[slot] = want.seq;
            ALOG(BL_LOG_INFO, "gact", "console ..%s asks for this console's history: play time is not published here, told so", SYNC_GROUP_TAIL(console));
            return;
        }
        if (send->console[0] && send->seq == want.seq) {
            ALOG(BL_LOG_VERBOSE, "gact", "request %u of console ..%s again: %s", (unsigned)want.seq, SYNC_GROUP_TAIL(console), send->active ? "being answered" : "answered already");
            return;
        }
        sync_ga_send_start(send, &g_ga_work, ACTIVITY_DIR, console, &want);
        return;
    }
    SyncGaStore *s = ga_store(console);
    if (!s) {
        ALOG(BL_LOG_VERBOSE, "gact", "nothing is kept of console ..%s: its document is passed over (%u B)", SYNC_GROUP_TAIL(console), (unsigned)len);
        return;
    }
    switch (what) {
    case SyncPeerDoc_Activity: sync_ga_store_today(s, payload, len, now, GA_TODAY_EVERY_MS); break;
    case SyncPeerDoc_Names:    sync_ga_store_names(s, payload, len); break;
    case SyncPeerDoc_Day:      if (len) sync_ga_store_day(s, &g_ga_work, payload, len, now); break;   // a day cleared on the broker stays kept here
    case SyncPeerDoc_Days:     sync_ga_store_days(s, &g_ga_work, payload, len, now); break;
    default: break;
    }
}

static void ga_tick(uint64_t now, bool online)
{
    const bool resumed = online && !g_ga_was_online;
    g_ga_was_online = online;
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++) {
        SyncGaStore *s = &g_ga_stores[i];
        if (!s->dir[0]) continue;
        char from[11];
        const SyncGaMode mode = sync_ga_choice(&g_ga_choices, s->console, from);
        const char *floor = mode == SyncGaMode_From ? from : "";
        if (sync_ga_store_fold_due(s, now)) {
            const uint64_t t0 = bl_now_ms();
            const bool ok = sync_ga_store_fold(s, &g_ga_work, floor, now);
            ALOG(ok ? BL_LOG_DEBUG : BL_LOG_WARN, "gact", "console ..%s: what waited %s in %u ms", SYNC_GROUP_TAIL(s->console), ok ? "put away" : "could not be put away",
                 (unsigned)(bl_now_ms() - t0));
        }
        if (!online) continue;
        const SyncGroupPeer *q = sync_group_peer(&g_peers, s->console);
        const bool peer_online = q && q->online == 1;
        const bool back = resumed || (peer_online && !g_ga_peer_online[i]);
        g_ga_peer_online[i] = peer_online;
        sync_ga_store_plan(s, mode, from, back, peer_online, now);
        if (resumed) s->want_dirty = true;   // a broker that lost its retained messages gets the request again
        if (!s->want_dirty) continue;
        char sub[48];
        snprintf(sub, sizeof(sub), "%.8s/" SYNC_GA_WANT_TOPIC, s->console);
        const size_t n = sync_ga_store_want(s, g_ga_msg, sizeof(g_ga_msg));
        const uint32_t h = n ? group_hash(g_ga_msg, n) : 0;
        if (!n && !s->want_hash && !resumed) {
            s->want_dirty = false;   // none was on the broker
        } else if (sync_engine_publish(&g_engine, sub, g_ga_msg, n, true) == 0) {
            s->want_dirty = false;
            s->want_hash = h;
            ALOG(BL_LOG_DEBUG, "gact", "request to console ..%s %s (%u B)", SYNC_GROUP_TAIL(s->console), n ? "published" : "taken off the broker", (unsigned)n);
        }
    }
    if (!online) return;
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++) {
        if (!g_ga_clear[i][0]) continue;
        char sub[48];
        snprintf(sub, sizeof(sub), "%.8s/" SYNC_GA_WANT_TOPIC, g_ga_clear[i]);
        if (sync_engine_publish(&g_engine, sub, "", 0, true) != 0) continue;
        ALOG(BL_LOG_DEBUG, "gact", "request to console ..%s taken off the broker", SYNC_GROUP_TAIL(g_ga_clear[i]));
        g_ga_clear[i][0] = '\0';
    }
    // The answers: a few days a turn, each kept until the broker took it.
    int left = GA_SENDS_A_TURN;
    for (size_t i = 0; i < SYNC_GROUP_MEMBERS_MAX && left > 0; i++) {
        SyncGaSend *send = &g_ga_sends[i];
        while (send->active && left > 0) {
            const SyncGaSend before = *send;
            const size_t n = sync_ga_send_next(send, &g_ga_work, ACTIVITY_DIR, NULL, 0, g_ga_msg, sizeof(g_ga_msg));
            if (!n) break;
            char sub[48];
            snprintf(sub, sizeof(sub), "%.8s/" SYNC_GA_DAYS_TOPIC, send->console);
            left--;
            if (sync_engine_publish(&g_engine, sub, g_ga_msg, n, false) != 0) {
                *send = before;   // not sent: the same day again at the next turn
                ALOG(BL_LOG_DEBUG, "gact", "a day for console ..%s was not sent: tried again", SYNC_GROUP_TAIL(send->console));
                left = 0;
            }
        }
    }
}

static void host_today(void *ctx, char out[11])
{
    (void)ctx;
    today_text(out, NULL);
}

static const SyncHost HOST = {
    NULL, host_state, host_activity, host_order, host_report, host_profiles, host_conf_changed,
    host_read_only, host_now_posix, host_log, host_integration, host_system, host_device, host_notices,
    host_relay, host_group, host_peer, host_common, host_people, host_today,
};


// ---- the loop ----

static bool sockets_up(void)
{
    if (g_sockets) return true;
    static const SocketInitConfig cfg = {
        .tcp_tx_buf_size = 0x2000,
        .tcp_rx_buf_size = 0x2000,
        .tcp_tx_buf_max_size = 0x8000,
        .tcp_rx_buf_max_size = 0x8000,
        // SNTP is the one UDP user (one 48-byte datagram each way, a day). With
        // no UDP buffers the network service gave the socket no room: the
        // clock check never got an answer and latest.conf's clock stayed empty.
        .udp_tx_buf_size = 0x400,
        .udp_rx_buf_size = 0x800,
        // The network service's room for this process's socket buffers, taken
        // from the heap: four times their sizes, libnx's own default. Seen
        // on a console: the loop stopped twice right after the week, the
        // next document being the games (64 KiB). Room of the buffers' own
        // size (one time) can be filled by it, and then the ACKs that would
        // empty it have none.
        .sb_efficiency = 4,
        .num_bsd_sessions = 3,   // the loop, the checks thread, and the watchdog's shutdown(), which does not wait behind a call that hangs
        .bsd_service_type = BsdServiceType_Auto,
    };
    const uint64_t t0 = bl_now_ms();
    const Result rc = socketInitialize(&cfg);
    g_sockets = R_SUCCEEDED(rc);
    ALOG(g_sockets ? BL_LOG_DEBUG : BL_LOG_WARN, "net", "sockets %s in %u ms (rc 0x%x)", g_sockets ? "ready" : "unavailable",
         (unsigned)(bl_now_ms() - t0), (unsigned)rc);
    return g_sockets;
}

// The orders done whose clearing the broker has not confirmed
// (orders_done.txt): a console restarted in between must not carry one out
// twice. Two small writes for an order; none otherwise.
static BlKvFile g_done_file;
static char     g_done_kept[128];
static uint32_t g_done_saved;

static void orders_done_load(void)
{
    const size_t n = read_file(ORDERS_DONE, g_text, sizeof(g_text));
    bl_kv_file_init(&g_done_file, g_done_kept, sizeof(g_done_kept));
    sync_engine_done_parse(&g_engine, &g_done_file, n ? g_text : "", n);
    g_done_saved = g_engine.done_changes;
}

static void orders_done_save(void)
{
    if (!g_engine_made || g_engine.done_changes == g_done_saved) return;
    g_done_saved = g_engine.done_changes;
    const size_t n = sync_engine_done_write(&g_engine, &g_done_file, g_text, SYNC_DONE_TEXT_MAX);
    const bool saved = n && write_file(ORDERS_DONE, g_text, n);
    ALOG(BL_LOG_VERBOSE, "order", "orders done %s (%u B)", saved ? "saved" : "NOT saved", (unsigned)n);
}

// ---- the child's time request ----

static void ask_load(void)
{
    char text[SYNC_ASK_TEXT_MAX];
    const size_t n = read_file(TIME_REQUEST, text, sizeof(text));
    sync_ask_parse(&g_ask, n ? text : "", n);
    g_ask_saved = g_ask.changes;
}

static void ask_save(void)
{
    if (g_ask.changes == g_ask_saved) return;
    g_ask_saved = g_ask.changes;
    char out[SYNC_ASK_TEXT_MAX];
    const size_t n = sync_ask_write(&g_ask, out, sizeof(out));
    if (n && write_file(TIME_REQUEST, out, n)) ALOG(BL_LOG_DEBUG, "ask", "request saved (%s)", sync_ask_status_name(g_ask.status));
    else ALOG(BL_LOG_ERROR, "ask", "the time request could not be written: lost if the console restarts");
}

// What PlayGuard asked (AskTime, GiveTime), the expiry, and what it reads back.
static void ask_tick(void)
{
    mutexLock(&g_lock);
    const bool want = g_shared.want_ask;
    const AgentAskTime ask = g_shared.ask;
    const uint16_t given = g_shared.given_min;
    g_shared.want_ask = false;
    g_shared.given_min = 0;
    mutexUnlock(&g_lock);
    char day[11];
    today_text(day, NULL);
    const uint64_t posix = host_now_posix(NULL);
    // Settings that could not be read do not turn the requests off.
    sync_ask_tick(&g_ask, !g_conf_ok || g_conf.time_requests, posix, day);
    if (given) sync_ask_grant(&g_ask, given, posix);
    const bool online = g_engine_on && sync_engine_online(&g_engine);
    if (want) {
        SyncAskBlock why = sync_ask_blocker(&g_ask, &g_conf, online && g_module_on, !may_write(), ask.limited_today != 0, posix);
        if (why == SyncAskBlock_None && (ask.minutes < SYNC_ASK_MIN_MINUTES || ask.minutes > SYNC_ASK_MAX_MINUTES))
            why = SyncAskBlock_Invalid;
        if (why == SyncAskBlock_None) sync_ask_make(&g_ask, ask.minutes, posix, day, bl_now_ms());
        else ALOG(BL_LOG_INFO, "ask", "no request made: %s", sync_ask_block_name(why));
        g_ask_refused = (uint8_t)why;
        g_ask_serial++;
    }
    if (g_engine_on && (want || given || g_ask.changes != g_ask_saved)) sync_engine_state_changed(&g_engine);
    AgentTimeRequest v;
    memset(&v, 0, sizeof(v));
    v.ts = g_ask.ts;
    v.minutes = g_ask.minutes;
    v.granted_min = g_ask.granted_min;
    v.status = (uint8_t)g_ask.status;
    v.enabled = g_conf.time_requests;
    v.block = (uint8_t)sync_ask_blocker(&g_ask, &g_conf, online && g_module_on, !may_write(), true, posix);
    v.refused = g_ask_refused;
    memcpy(v.id, g_ask.id, sizeof(v.id));
    v.serial = g_ask_serial;
    mutexLock(&g_lock);
    g_shared.time_request = v;
    mutexUnlock(&g_lock);
    ask_save();
}

static void engine_start(void)
{
    g_tcp.fd = -1;
    memset(&g_tls, 0, sizeof(g_tls));
    g_tls.tcp.fd = -1;
    const BlIo io = g_conf.tls ? bl_tls_io(&g_tls, g_conf.ca_file) : bl_tcp_io(&g_tcp);
    if (g_engine_made) {
        sync_engine_restart(&g_engine, &g_conf, io);
    } else {
        sync_engine_init(&g_engine, &g_conf, io, &HOST, bl_now_ms, "agent", AGENT_VERSION);
        g_engine.group_confirm = true;
        sync_engine_set_ask(&g_engine, &g_ask);
        g_engine_made = true;
        orders_done_load();
    }
    sync_engine_set_module(&g_engine, g_module_on);
    g_engine_on = true;
    mutexLock(&g_lock);
    sync_conf_device_id(&g_conf, g_shared.console_id);   // this system's
    mutexUnlock(&g_lock);
    ALOG(BL_LOG_INFO, "link", "started (%.64s:%u, %s)", g_conf.host, (unsigned)g_conf.port, g_conf.tls ? "tls" : "tcp");
    ALOG(BL_LOG_DEBUG, "link", "engine: base %.60s, client %s, certificate %s, user %s", g_engine.base, "agent",
         g_conf.ca_file[0] ? g_conf.ca_file : "console store", g_conf.username[0] ? "set" : "none");
}

static void engine_stop(void)
{
    if (!g_engine_on) return;
    ALOG(BL_LOG_INFO, "link", "stopped");
    sync_engine_stop(&g_engine);
    g_engine_on = false;
}

// The loop not turned for a minute: said once in the log, with where it
// stopped, and again when it turns. Stopped in the network, the socket is
// shut down from here (the call then returns, and the link connects again);
// in a service, nothing can free it from outside, and the log says which.
#define WATCHDOG_MS 60000ULL
static Thread g_watchdog;
// The sleeps the watchdog sees as late rounds: out of a read's duration (the
// console's clock runs in sleep, and a call blocked around it took the night).
#define WATCHDOG_ROUND_MS 5000u
#define WATCHDOG_ASLEEP_MS 10000u

// The watchdog's lines, kept on the SD card too: a console restarted to free
// the link loses the log above (PlayGuard's report shows both). Started again
// past 16 KiB. When the card is what hangs, this waits, after the log above.
static void watchdog_keep(const char *line)
{
    if (!g_home_ready) return;   // agent.log has the line
    char stamp[32];
    if (!wall_stamp(stamp)) snprintf(stamp, sizeof(stamp), "(time unknown)");
    struct stat st;
    const bool full = stat(AGENT_WATCHDOG, &st) == 0 && st.st_size > 16 * 1024;
    FILE *f = open_write(AGENT_WATCHDOG, !full);
    if (!f) return;
    fprintf(f, "%s %s\n", stamp, line);
    fclose(f);
}

static void watchdog(void *arg)
{
    (void)arg;
    uint64_t told = 0, prev = 0, seen_turn = 0, slept_at_turn = 0;
    const char *read_told = NULL;
    for (;;) {
        svcSleepThread(WATCHDOG_ROUND_MS * 1000000ULL);
        const uint64_t turn = g_turn_ms, now = bl_now_ms();
        const uint64_t slept = bl_awake_tick(&g_awake, now, WATCHDOG_ROUND_MS, WATCHDOG_ASLEEP_MS);
        // The gap of every round that came late, whatever it led to: a sleep
        // the ticker does not see (the threads ran on) leaves no gap at all.
        const uint64_t gap = bl_awake_last_gap(&g_awake);
        if (gap >= 1000) ALOG(BL_LOG_DEBUG, "watch", "round came %llu ms late (a sleep is over %u ms): %s",
                              (unsigned long long)gap, (unsigned)WATCHDOG_ASLEEP_MS, slept ? "slept" : "not a sleep");
        if (slept) {
            // The date too: the journal's lines carry the time of day only, and a console
            // that froze is read days later. What it was doing when its threads stopped
            // is the last line of the life marks (pulse_thread), not known here.
            char stamp[32];
            if (!wall_stamp(stamp)) snprintf(stamp, sizeof(stamp), "(time unknown)");
            ALOG(BL_LOG_INFO, "watch", "the console slept for %llu s and woke on %s: not counted in the reads nor in the loop's delay",
                 (unsigned long long)(slept / 1000), stamp);
        }
        // The ledger as of the turn seen: the loop's delay is what it is awake.
        if (turn != seen_turn) {
            seen_turn = turn;
            slept_at_turn = bl_awake_total(&g_awake);
        }
        const uint64_t late = turn && now > turn ? bl_awake_span(&g_awake, turn, now, slept_at_turn) : 0;
        ALOG(BL_LOG_VERBOSE, "watch", "loop last turned %u ms ago, in %s", (unsigned)late, g_phase);
        // A round long after the last one (the console slept, and the tick
        // may have run on): the loop has not had its chance to turn yet.
        const bool awake = prev && now - prev < 15000;
        prev = now;
        if (told && turn != told) {
            told = 0;
            ALOG(BL_LOG_WARN, "watch", "the loop turns again");
            watchdog_keep("the loop turns again");
        }
        // A read of the console stuck in a service, on the thread of the
        // readings: the loop is free, but the figures age; said once.
        uint64_t read_for = 0;
        const char *stage = console_read_stage(&read_for);
        if (!stage || read_for < READ_STUCK_MS) {
            read_told = NULL;
        } else if (awake && stage != read_told) {
            read_told = stage;
            char line[AGENT_LOG_LINE];
            snprintf(line, sizeof(line), "a read of %s has not returned for %llu s", stage,
                     (unsigned long long)(read_for / 1000));
            ALOG(BL_LOG_WARN, "watch", "%s", line);
            watchdog_keep(line);
        }
        if (!awake || !turn || now < turn || late < WATCHDOG_MS || told == turn) continue;
        told = turn;
        ALOG(BL_LOG_DEBUG, "watch", "loop late by %u ms, in %s (link socket %d)", (unsigned)late, g_phase,
             g_conf.tls ? g_tls.tcp.fd : g_tcp.fd);
        const char *where = g_phase;
        bool freed = false;
        if (where == PHASE_LINK || where == PHASE_HANDOVER || where == PHASE_ICON) {
            const int fd = g_conf.tls ? g_tls.tcp.fd : g_tcp.fd;
            freed = fd >= 0 && shutdown(fd, SHUT_RDWR) == 0;
        }
        char line[AGENT_LOG_LINE];
        snprintf(line, sizeof(line), "the loop has not turned for %llu s, stopped in %s%s",
                 (unsigned long long)(late / 1000), where, freed ? ": its socket shut down to free it" : "");
        ALOG(BL_LOG_ERROR, "watch", "%s", line);
        watchdog_keep(line);
    }
}

// ---- the life marks ----
// A console that freezes writes nothing more, and the agent is not told that a
// sleep is coming (it does not register with psc, so that it can never hold
// one back): the journal alone cannot say when the console stopped. A thread
// of its own leaves a line in agent-pulse.log (bl_pulse.h) every 5 s in the
// two minutes after a start or a wake, then every minute, and at once when
// the link comes up or goes down. Each line is one short append, straight to
// the card: it does not wait for the loop, which may be what is stuck. A
// thread apart from the watchdog, so that a card that hangs never keeps the
// watchdog from freeing the loop. Asleep, nothing runs: no write, no battery.
// The file is for a person (and a report): 256 KB, then one older file.
#define AGENT_PULSE_PATH "sdmc:/" BL_AGENT_PULSE_FILE
#define PULSE_MAX_KB     BL_LOG_KB_MIN
#define PULSE_KEEP       1
static Thread g_pulse_thread;

static void pulse_thread(void *arg)
{
    (void)arg;
    BlPulse pulse;
    bl_pulse_init(&pulse);
    bool was_on = true, failed = false;
    uint32_t written = 0;
    for (;;) {
        const uint64_t now = bl_now_ms();
        const BlPulseWhy why = bl_pulse_round(&pulse, now, g_link_up);
        const bool on = g_pulse_on && s_sd_mounted;
        if (on != was_on) {
            was_on = on;
            ALOG(BL_LOG_DEBUG, "pulse", "marks %s (%s)", on ? "written again" : "not written",
                 !s_sd_mounted ? "no card" : g_pulse_on ? "turned on" : "turned off in agent.conf");
        }
        if (why != BlPulse_None && on) {
            char stamp[32], line[BL_PULSE_LINE_MAX + 2], clean[BL_PULSE_LINE_MAX + 2];
            if (!wall_stamp(stamp)) stamp[0] = '\0';
            const uint64_t turn = g_turn_ms;
            uint64_t read_for = 0;
            const char *stage = console_read_stage(&read_for);
            bl_pulse_line(&pulse, why, now, stamp, turn && now > turn ? now - turn : 0, g_phase, stage, read_for, line, sizeof(line) - 1);
            // Only times, counts and the agent's own words; through the journal's filter all the same.
            mutexLock(&g_lock);
            bl_redact(&g_redact, line, clean, sizeof(clean) - 1);
            mutexUnlock(&g_lock);
            size_t n = strlen(clean);
            clean[n++] = '\n';
            const uint64_t t0 = bl_now_ms();
            const bool ok = n > 1 && bl_log_append(AGENT_PULSE_PATH, PULSE_MAX_KB, PULSE_KEEP, clean, n);
            const uint32_t took = (uint32_t)(bl_now_ms() - t0);
            if (ok) written++;
            if (why == BlPulse_Wake)
                ALOG(BL_LOG_DEBUG, "pulse", "wake %u marked after %llu s asleep, link %s, loop in %s", (unsigned)pulse.wakes,
                     (unsigned long long)(pulse.slept_ms / 1000), g_link_up ? "up" : "down", g_phase);
            ALOG(BL_LOG_VERBOSE, "pulse", "%s mark %s in %u ms (%u written, %u B)", bl_pulse_why_name(why), ok ? "written" : "not written",
                 (unsigned)took, (unsigned)written, (unsigned)n);
            // The card that refuses is said once, and once more when it takes a mark again.
            if (!ok && !failed) ALOG(BL_LOG_WARN, "pulse", "cannot write a life mark to the card (errno %d): the next ones are tried", errno);
            if (ok && failed) ALOG(BL_LOG_INFO, "pulse", "life marks written again");
            failed = !ok;
            if (ok && took >= READ_SLOW_MS) ALOG(warn_unless_woke(), "pulse", "a life mark took %u ms to write", (unsigned)took);
        }
        svcSleepThread((u64)BL_PULSE_ROUND_MS * 1000000ULL);
    }
}

// ---- the checks: the newest versions and the clocks ----
// What the app used to read when it was opened, read here every 12 h and 24 h
// (agent.conf: both checks on by default): the newest Atmosphère, hekate, sys-patch and
// Home Assistant integration from their release pages (the redirect of
// releases/latest, no API call and so no rate limit), the newest firmware from
// switchbrew's System_Versions table, and the console's clocks against a time
// server. Kept in latest.conf for the homebrews and in the system document
// for Home Assistant. A thread of its own, since each exchange waits on the
// network for seconds: the loop and its keep-alives never do. One check at
// a time, after a failure again 10 minutes later, then 20, up to 2 hours.
#define LATEST_PATH      "sdmc:/" BL_LATEST_FILE
#define CHECKS_USER_AGENT "boreale-link/" AGENT_VERSION
#define CHECKS_HTTP_MS   20000
#define CHECKS_TOTAL_MS  45000
#define FIRMWARE_PAGE    "/w/index.php?title=System_Versions&action=raw"
#define FIRMWARE_MAX     (256 * 1024)

static Thread g_checks;

// A check that fails on its first try, or in the minutes after a wake, is the
// network not being back yet: its lines are Debug and Info and the thread says
// once that it will try again. From the second failure in a row, outside a wake,
// they are warnings: a problem that stays. Set by the thread before each check.
static volatile bool g_check_quiet;

static BlLogLevel check_warn(BlLogLevel quiet)
{
    return g_check_quiet ? quiet : BL_LOG_WARN;
}

// POSIX seconds from the wall clock the loop reads once a turn; 0 unknown.
static int64_t checks_now(void)
{
    const u64 wall = g_wall_posix;
    if (!wall) return 0;
    const uint64_t now = bl_now_ms(), read = g_wall_ms;
    return (int64_t)(wall + (now > read ? (now - read) / 1000 : 0));
}

// Every check: each wait 20 s, 45 s for the whole exchange; a connection that
// fails or is lost before an answer is replaced once, 3 s later.
static BlIo checks_io(void *ctx)
{
    BlTls *tls = ctx;
    memset(tls, 0, sizeof(*tls));
    tls->tcp.fd = -1;
    return bl_tls_io(tls, NULL);
}

static void checks_sleep(int ms) { svcSleepThread((u64)ms * 1000000ULL); }

static BlHttpReq checks_req(const char *host, const char *path)
{
    BlHttpReq q = { .host = host, .port = 443, .path = path, .user_agent = CHECKS_USER_AGENT, .timeout_ms = CHECKS_HTTP_MS,
                    .total_ms = CHECKS_TOTAL_MS, .retries = 1, .retry_wait_ms = 3000, .sleep_ms = checks_sleep };
    return q;
}

// The newest release of `repo` ("owner/name"): where releases/latest leads.
static bool latest_release(BlTls *tls, const char *repo, char *version, size_t cap)
{
    char path[160];
    snprintf(path, sizeof(path), "/%s/releases/latest", repo);
    BlHttpResult r;
    char tag[BL_LATEST_VER_MAX];
    const uint64_t t0 = bl_now_ms();
    const BlHttpReq rq = checks_req("github.com", path);
    const bool got = bl_http_fetch(checks_io, tls, &rq, &r);
    ALOG(BL_LOG_DEBUG, "check", "GET github.com%.100s: status %d, %u ms%s%.60s", path, (int)r.status, (unsigned)(bl_now_ms() - t0),
         r.error[0] ? ", " : "", r.error);
    if (!got || r.status < 300 || r.status > 399 || !bl_tag_of_url(r.location, tag, sizeof(tag)) ||
        !bl_version_of_tag(tag, version, cap)) {
        ALOG(check_warn(BL_LOG_DEBUG), "check", "%.64s: no release (%.64s, status %d)", repo, r.error[0] ? r.error : "no redirect to a release", (int)r.status);
        return false;
    }
    ALOG(BL_LOG_DEBUG, "check", "%.64s: %.32s", repo, version);
    return true;
}

static bool firmware_piece(void *ctx, const char *data, size_t len)
{
    bl_firmware_scan_feed((BlFirmwareScan *)ctx, data, len);
    return true;
}

// The table's ETag of the last full read, kept for the next check (in memory
// only: a restart reads the table once more). Sent back only with the version
// it belongs to, so a 304 can say "the same" for something known.
static char g_firmware_etag[BL_HTTP_ETAG_MAX];

// `known`: the firmware version last read ("" when none), returned as is when the table did not change.
static bool latest_firmware(BlTls *tls, const char *known, char *version, size_t cap)
{
    static BlFirmwareScan scan;
    bl_firmware_scan_init(&scan);
    BlHttpResult r;
    const uint64_t t0 = bl_now_ms();
    BlHttpReq rq = checks_req("switchbrew.org", FIRMWARE_PAGE);
    rq.on_body = firmware_piece;
    rq.ctx = &scan;
    rq.max_body = FIRMWARE_MAX;
    if (known[0] && g_firmware_etag[0]) rq.if_none_match = g_firmware_etag;
    const bool got = bl_http_fetch(checks_io, tls, &rq, &r);
    ALOG(BL_LOG_DEBUG, "check", "GET switchbrew.org System_Versions%s: status %d, %u B, %u ms, %d connection(s)%s%.60s",
         rq.if_none_match ? " (conditional)" : "", (int)r.status, (unsigned)r.body_bytes, (unsigned)(bl_now_ms() - t0), r.attempts,
         r.error[0] ? ", " : "", r.error);
    if (got && r.status == 304 && rq.if_none_match) {
        ALOG(BL_LOG_DEBUG, "check", "firmware: table unchanged (%.16s)", known);
        snprintf(version, cap, "%s", known);
        return true;
    }
    if (!got || r.status != 200 || r.error[0]) {   // a table cut short would tell an older version
        ALOG(check_warn(BL_LOG_DEBUG), "check", "firmware: switchbrew (%.64s, status %d)", r.error[0] ? r.error : "not 200", (int)r.status);
        return false;
    }
    const char *best = bl_firmware_scan_end(&scan);
    if (!*best) {
        ALOG(BL_LOG_WARN, "check", "firmware: no version in switchbrew's table");
        return false;
    }
    snprintf(version, cap, "%s", best);
    snprintf(g_firmware_etag, sizeof(g_firmware_etag), "%s", r.etag);
    ALOG(BL_LOG_DEBUG, "check", "firmware: %.16s%s%.40s", version, r.etag[0] ? ", etag " : "", r.etag);
    return true;
}

static void latest_save(const BlLatest *l)
{
    if (!bl_latest_may_write(l)) return;   // a newer schema's file: read, never written over
    static char text[1024];
    const size_t n = bl_latest_write(l, text, sizeof(text));
    mkdir("sdmc:/config/boreale", 0777);
    if (!n || !write_file(LATEST_PATH, text, n)) ALOG(BL_LOG_ERROR, "check", "cannot write latest.conf");
}

// All the versions; true when at least one was read (the others keep what
// was known). `now`: Unix time.
static bool checks_versions(BlTls *tls, int64_t now)
{
    static const struct { const char *repo; size_t at; } RELEASES[] = {
        { "Atmosphere-NX/Atmosphere", offsetof(BlLatest, atmosphere) },
        { "CTCaer/hekate", offsetof(BlLatest, hekate) },
        { "impeeza/sys-patch", offsetof(BlLatest, syspatch) },
        { "boreale-labs/boreale-ha", offsetof(BlLatest, integration) },
        { "boreale-labs/boreale-link", offsetof(BlLatest, agent) },
    };
    BlLatest l;
    mutexLock(&g_lock);
    l = g_latest;
    mutexUnlock(&g_lock);
    bool any = false;
    char v[BL_LATEST_VER_MAX];
    const uint64_t t0 = bl_now_ms();
    ALOG(BL_LOG_DEBUG, "check", "versions: checking %u releases and the firmware table", (unsigned)(sizeof(RELEASES) / sizeof(RELEASES[0])));
    for (size_t i = 0; i < sizeof(RELEASES) / sizeof(RELEASES[0]); i++) {
        if (!latest_release(tls, RELEASES[i].repo, v, sizeof(v))) continue;
        snprintf((char *)&l + RELEASES[i].at, BL_LATEST_VER_MAX, "%s", v);
        any = true;
    }
    if (latest_firmware(tls, l.firmware, v, sizeof(v))) {
        snprintf(l.firmware, sizeof(l.firmware), "%s", v);
        any = true;
    }
    if (!any) {
        ALOG(check_warn(BL_LOG_INFO), "check", "versions: nothing read (%u ms)%s", (unsigned)(bl_now_ms() - t0), g_check_quiet ? ", the network is not back yet?" : "");
        return false;
    }
    ALOG(BL_LOG_DEBUG, "check", "versions: done in %u ms (sys-patch %.16s, boreale-ha %.16s, agent %.16s, firmware %.16s)", (unsigned)(bl_now_ms() - t0),
         l.syspatch[0] ? l.syspatch : "?", l.integration[0] ? l.integration : "?", l.agent[0] ? l.agent : "?", l.firmware[0] ? l.firmware : "?");
    l.checked = now;
    mutexLock(&g_lock);
    g_latest = l;
    mutexUnlock(&g_lock);
    latest_save(&l);
    ALOG(BL_LOG_INFO, "check", "versions: Atmosphère %.16s, hekate %.16s", l.atmosphere[0] ? l.atmosphere : "?", l.hekate[0] ? l.hekate : "?");
    return true;
}

// The time server's last answer and bl_now_ms when it came, under g_lock.
static int64_t  g_true_posix;   // 0: none since the start
static uint64_t g_true_ms;

// The clock tells the time server's time. A sleep the ticker did not count
// makes it false until the next check, never wrongly true.
static bool clock_is_right(int64_t posix)
{
    mutexLock(&g_lock);
    const int64_t at = g_true_posix ? g_true_posix + (int64_t)((bl_now_ms() - g_true_ms) / 1000) : 0;
    mutexUnlock(&g_lock);
    return at && posix > at - 120 && posix < at + 120;
}

// The console's clocks against the time server: the network clock (what the
// play timer counts on) and the user clock, each in seconds ahead of it.
static bool checks_clock(const BlAgentConf *conf, int64_t now)
{
    uint64_t server = 0, received = 0;
    char err[96];
    const uint64_t t0 = bl_now_ms();
    if (!bl_ntp_sample(conf->ntp_server, 2500, 2, &server, &received, err, sizeof(err))) {
        ALOG(check_warn(BL_LOG_INFO), "clock", "check: %.90s (%u ms)", err, (unsigned)(bl_now_ms() - t0));
        return false;
    }
    TimeSnapshot clocks;
    time_clock_snapshot(&clocks);
    // The server's time at the moment the clocks were read.
    const int64_t at = (int64_t)server + (int64_t)((bl_now_ms() - received) / 1000);
    const bool net_ok = R_SUCCEEDED(clocks.network_rc), user_ok = R_SUCCEEDED(clocks.user_rc);
    ALOG(BL_LOG_DEBUG, "clock", "snapshot: service 0x%x, network 0x%x (module %u, desc %u), user 0x%x (module %u, desc %u), local 0x%x, accurate %d (0x%x), automatic %d (0x%x)",
         (unsigned)clocks.service_rc, (unsigned)clocks.network_rc, (unsigned)R_MODULE(clocks.network_rc), (unsigned)R_DESCRIPTION(clocks.network_rc),
         (unsigned)clocks.user_rc, (unsigned)R_MODULE(clocks.user_rc), (unsigned)R_DESCRIPTION(clocks.user_rc), (unsigned)clocks.local_rc,
         clocks.accuracy, (unsigned)clocks.accuracy_rc, clocks.automatic, (unsigned)clocks.automatic_rc);
    // The same failure at every check is said once (the line above has it each time).
    static BlTraceFail net_fail, user_fail;
    const BlLogLevel net_level = bl_trace_fail_level(&net_fail, clocks.network_rc, check_warn(BL_LOG_INFO));
    const BlLogLevel user_level = bl_trace_fail_level(&user_fail, clocks.user_rc, check_warn(BL_LOG_INFO));
    if (!net_ok)
        ALOG(net_level, "clock", "check: the network clock cannot be read (0x%x)%s%s", (unsigned)clocks.network_rc,
             bl_trace_sm_hint(clocks.network_rc), user_ok ? "; the user clock is published alone" : "");
    if (!user_ok)
        ALOG(user_level, "clock", "check: the user clock cannot be read (0x%x)%s", (unsigned)clocks.user_rc, bl_trace_sm_hint(clocks.user_rc));
    BlLatest l;
    mutexLock(&g_lock);
    l = g_latest;
    mutexUnlock(&g_lock);
    // What could be read is published; what could not carries its code, never a drift of 0.
    l.clock_checked = now;
    l.clock_network_rc = net_ok ? 0 : (uint32_t)clocks.network_rc;
    l.clock_user_rc = user_ok ? 0 : (uint32_t)clocks.user_rc;
    l.clock_network = net_ok ? (int32_t)((int64_t)clocks.network_time - at) : 0;
    l.clock_user = user_ok ? (int32_t)((int64_t)clocks.user_time - at) : 0;
    ALOG(BL_LOG_DEBUG, "clock", "ntp %.64s: sample in %u ms, network clock %+d s (%s), user clock %+d s (%s)", conf->ntp_server,
         (unsigned)(bl_now_ms() - t0), (int)l.clock_network, net_ok ? "read" : "unreadable", (int)l.clock_user, user_ok ? "read" : "unreadable");
    snprintf(l.clock_server, sizeof(l.clock_server), "%s", conf->ntp_server);
    mutexLock(&g_lock);
    g_latest = l;
    g_true_posix = (int64_t)server;
    g_true_ms = received;
    mutexUnlock(&g_lock);
    latest_save(&l);
    return net_ok || user_ok;   // neither: nothing was learned, try again later
}

static void checks_conf(BlAgentConf *conf, uint64_t *mtime)
{
    const uint64_t m = mtime_of(AGENT_CONF_PATH);
    if (m == *mtime) return;
    *mtime = m;
    static char text[1024];
    const size_t n = m ? read_file(AGENT_CONF_PATH, text, sizeof(text)) : 0;
    bl_agent_conf_parse(conf, text, n);   // absent: both checks on, Info, 512 KB x 3
#ifdef __SWITCH2__
    // No version is looked for there, whatever the file says: what they name
    // (Atmosphère, hekate, sys-patch) is Switch 1's, and apps hide the setting.
    conf->check_versions = false;
#endif
    ALOG(BL_LOG_DEBUG, "conf", "agent.conf %s: versions check %s, clock check %s, ntp %.64s", n ? "read" : "absent",
         conf->check_versions ? "on" : "off", conf->check_clock ? "on" : "off", conf->ntp_server);
    log_conf_apply(conf);
}

// ---- the waiting backups ----
// agent_outbox.c, on the checks thread. It needs the network with the link on
// or off, and no game in front: the loop brings the sockets up and reads what
// is in front while a backup is due (outbox_look).

#ifndef CHECKS_TICK_MS
#define CHECKS_TICK_MS 10000
#endif
#define OUTBOX_LOOK_MS 2000ULL

static volatile bool g_outbox_due;
static volatile int  g_outbox_game = -1;   // -1 not known, 0 none in front, 1 one is

static bool sockets_up(void);

static void outbox_look(uint64_t now)
{
    static uint64_t looked;
    if (!g_outbox_due) {
        g_outbox_game = -1;
        return;
    }
    if (!g_stopped) sockets_up();
    if (looked && now - looked < OUTBOX_LOOK_MS) return;
    looked = now;
    u64 playing = 0, since = 0, waiting = 0;
    // A read that fails keeps a game in front: rather late than in its way.
    g_outbox_game = R_SUCCEEDED(playstats_front(&playing, &since, &waiting)) && !playing ? 0 : 1;
}

#ifndef __SWITCH2__
static bool outbox_ready(void *ctx)
{
    (void)ctx;
    return g_sockets && !g_stopped && g_outbox_game == 0 && !agent_exit_requested();
}

static bool outbox_begin(void *ctx, const char *homebrew)
{
    (void)ctx;
    mutexLock(&g_lock);
    const bool ours = agent_relay_send_begin(&g_relay, homebrew);
    mutexUnlock(&g_lock);
    return ours;
}

static bool outbox_held(void *ctx, const char *homebrew)
{
    (void)ctx;
    mutexLock(&g_lock);
    const bool held = agent_relay_held(&g_relay, homebrew);
    mutexUnlock(&g_lock);
    return held;
}

static void outbox_end(void *ctx)
{
    (void)ctx;
    mutexLock(&g_lock);
    agent_relay_send_end(&g_relay);
    mutexUnlock(&g_lock);
}

static int64_t outbox_now(void *ctx)
{
    (void)ctx;
    return checks_now();
}

static void outbox_hide(void *ctx, const char *host)
{
    (void)ctx;
    log_hide(BlRedact_Broker, host);
}
#endif

static uint64_t checks_retry_ms(unsigned fails)
{
    const unsigned shift = fails > 4 ? 4 : (fails ? fails - 1 : 0);
    const uint64_t ms = (10ULL * 60 * 1000) << shift;
    return ms > 2ULL * 3600 * 1000 ? 2ULL * 3600 * 1000 : ms;
}

static void checks_thread(void *arg)
{
    (void)arg;
    static BlAgentConf conf;
    static BlTls tls;
    uint64_t conf_mtime = 1, versions_retry = 0, clock_retry = 0;
    unsigned versions_fails = 0, clock_fails = 0;
    bool loaded = false;
    bl_agent_conf_defaults(&conf);
#ifndef __SWITCH2__
    static AgentOutboxEnv outbox = { .root = "sdmc:/", .now = outbox_now, .ready = outbox_ready, .begin = outbox_begin,
                                     .held = outbox_held, .end = outbox_end, .hide = outbox_hide };
    agent_outbox_platform(&outbox);
#endif
    for (;;) {
        svcSleepThread((u64)CHECKS_TICK_MS * 1000000ULL);
        if (!s_sd_mounted) continue;
        checks_conf(&conf, &conf_mtime);
#ifndef __SWITCH2__
        // Not on a Switch 2 yet: spl and ssl were never tried in a kaiHEN plugin.
        g_outbox_due = agent_outbox_step(&outbox);
#endif
        if (!loaded) {
            // The last reading, from the card: a restart does not start over.
            static char text[1024];
            const size_t n = read_file(LATEST_PATH, text, sizeof(text));
            BlLatest l;
            bl_latest_parse(&l, n ? text : "", n);
#ifdef __SWITCH2__
            const bool forgot = bl_latest_forget_versions(&l);   // what an earlier plugin read
#endif
            mutexLock(&g_lock);
            g_latest = l;
            mutexUnlock(&g_lock);
#ifdef __SWITCH2__
            if (forgot) {
                ALOG(BL_LOG_INFO, "check", "versions an earlier plugin read are taken out of latest.conf");
                latest_save(&l);
            }
#endif
            loaded = true;
        }
        const bool want = conf.check_versions || conf.check_clock;
        mutexLock(&g_lock);
        const bool was_on = g_checks_on;
        g_checks_on = want;
        mutexUnlock(&g_lock);
        if (was_on != want) ALOG(BL_LOG_DEBUG, "check", "checks %s", want ? "on" : "off");
        const int64_t now = checks_now();
        if (!want || !now || !g_sockets || g_stopped) continue;
        BlLatest cur;
        mutexLock(&g_lock);
        cur = g_latest;
        mutexUnlock(&g_lock);
        const uint64_t tick = bl_now_ms();
        if (conf.check_versions && bl_latest_versions_due(&cur, now) && tick >= versions_retry) {
            g_check_quiet = versions_fails == 0 || just_woke();
            if (checks_versions(&tls, now)) {
                versions_fails = 0;
            } else {
                versions_retry = tick + checks_retry_ms(++versions_fails);
                ALOG(BL_LOG_INFO, "check", "versions failed (%u in a row): again in %u min", versions_fails, (unsigned)(checks_retry_ms(versions_fails) / 60000));
            }
        }
        if (conf.check_clock && bl_latest_clock_due(&cur, now) && tick >= clock_retry) {
            g_check_quiet = clock_fails == 0 || just_woke();
            if (checks_clock(&conf, now)) {
                clock_fails = 0;
            } else {
                clock_retry = tick + checks_retry_ms(++clock_fails);
                ALOG(BL_LOG_INFO, "check", "clock check failed (%u in a row): again in %u min", clock_fails, (unsigned)(checks_retry_ms(clock_fails) / 60000));
            }
        }
    }
}

// ---- the local rules ----
//
// PlayGuard's rules for the play timer (a weekly budget, breaks) are applied
// here, whatever is running and with or without the remote link: every
// SYNC_RULES_EVERY_MS the agent reads rules.json, the console's limits and
// today's play time (1952), and writes the limits through the same gate as an
// order from the broker (sync_exec). What to write is sync_rules.h's. Nothing
// runs while PlayGuard is open (it is then the only one reading the console
// and applies its own rules), while the agent is asked to leave the broker,
// or without PlayGuard's module. No rules.json, or an unreadable or newer
// one: the console is left as it is.
#if PT_DAY_NOLIMIT != SYNC_RULES_NOLIMIT
#error "sync_rules.h's no-limit value must be the console layer's"
#endif
static SyncWeekLedger g_ledger;           // the weekly budget's day ledger (week_ledger.txt)
static bool           g_ledger_read;
static bool           g_ledger_dirty;
static uint64_t       g_ledger_saved_at;
// The ledger is written when a date is new, and otherwise at most this often
// (an agent that restarts loses what the play log, counted too, gives back).
#define LEDGER_SAVE_EVERY_MS (5 * 60 * 1000ULL)

static char g_state_text[512];   // rules_state.txt (g_text may hold rules.json meanwhile)
static void rules_state_save(void)
{
    char out[256];
    const size_t n = sync_rules_state_write(&g_rules_state, out, sizeof(out));
    if (n) write_file(RULES_STATE, out, n);
    ALOG(BL_LOG_DEBUG, "rules", "state saved (%u B)", (unsigned)n);
}

static void ledger_save(uint64_t now)
{
    g_ledger_dirty = false;
    g_ledger_saved_at = now ? now : 1;
    char out[512];
    const size_t n = sync_week_ledger_write(&g_ledger, out, sizeof(out));
    if (n) write_file(WEEK_LEDGER, out, n);
    ALOG(BL_LOG_DEBUG, "week", "ledger saved (%u B)", (unsigned)n);
}

// The agent's record (rules_state.txt), read once, and again after PlayGuard,
// which adds the days it lowered itself.
static void rules_state_load(void)
{
    if (g_rules_state_read) return;
    const size_t m = read_file(RULES_STATE, g_state_text, sizeof(g_state_text));
    sync_rules_state_parse(&g_rules_state, m ? g_state_text : "", m);
    g_rules_state_read = true;
}

static bool rules_owns_any(void)
{
    for (int d = 0; d < 7; d++)
        if (g_rules_state.written[d] != SYNC_RULES_NONE) return true;
    return false;
}

// rules.json (its text in g_text) after an order turned a rule on or off, from
// `text` (the order's own key already set) into `out`: the file is on as long
// as a rule needs it, as PlayGuard keeps it. Turned on, it takes the week the
// parent has now (the file's is from the last time it was on); a day the agent
// has not put back yet keeps the file's.
static bool rules_switch(const SyncRules *was, bool on, const char *text, size_t len, char *out, size_t cap, size_t *n,
                         SyncReason *why)
{
    uint16_t week[7];
    memcpy(week, was->nominal, sizeof(week));
    *why = SyncReason_Busy;
    if (on && !was->active) {
        static PtState pt;
        pctl_play_timer_query(&pt);
        if (!pt.fw_supported || !pt.valid) {
            *why = pt.fw_supported ? SyncReason_PctlError : SyncReason_Unsupported;
            return false;
        }
        rules_state_load();
        sync_exec_parent_week(&pt, &g_records, week);
        for (int d = 0; d < 7; d++)
            if (g_rules_state.written[d] != SYNC_RULES_NONE && week[d] == g_rules_state.written[d]) week[d] = was->nominal[d];
        ALOG(BL_LOG_INFO, "rules", "turned on by an order: the console's week taken as the parent's");
    }
    return sync_rules_set_week(text, len, week, on, out, cap, n);
}

// An order for the pauses (break_interval, break_pause): rules.json's `breaks`
// is rewritten, every other key as it was, and the next reading applies it.
// Needs the file PlayGuard keeps (its week is not ours to invent) and, for the
// length of a pause, the pauses on.
static void exec_breaks(const SyncIntent *in, SyncOutcome *out)
{
    out->applied = false;
    if (!RULES_JSON[0]) {
        out->reason = SyncReason_NoRules;
        return;
    }
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    if (!r.valid) {
        ALOG(BL_LOG_DEBUG, "breaks", "order refused: rules.json absent or unreadable (%u B)", (unsigned)n);
        out->reason = SyncReason_NoRules;
        return;
    }
    ALOG(BL_LOG_DEBUG, "breaks", "order: kind %d, %d min (now %s, interval %d, pause %d)", (int)in->kind, (int)in->minutes,
         r.breaks.enabled ? "on" : "off", (int)r.breaks.interval_min, (int)r.breaks.pause_min);
    SyncBreaks b = r.breaks;
    if (in->kind == SyncIntent_BreakInterval) {
        if (in->minutes == 0) {
            b.enabled = false;
        } else {
            // Turned on with the usual 5 minutes (shorter when the interval is).
            if (!b.enabled) b.pause_min = in->minutes > 5 ? 5 : in->minutes - 1;
            b.interval_min = in->minutes;
            b.enabled = true;
        }
    } else {
        if (!b.enabled) {
            out->reason = SyncReason_BreaksOff;
            return;
        }
        b.pause_min = in->minutes;
    }
    if (b.enabled && !sync_breaks_valid(&b)) {   // a pause as long as the interval
        out->reason = SyncReason_OutOfRange;
        return;
    }
    static char text[SYNC_RULES_FILE_MAX];
    size_t len = 0;
    static char own[SYNC_RULES_FILE_MAX];
    size_t own_len = 0;
    out->reason = SyncReason_Busy;
    if (!sync_rules_set_breaks(g_text, n, &b, own, sizeof(own), &own_len) ||
        !rules_switch(&r, b.enabled || r.week_budget_min, own, own_len, text, sizeof(text), &len, &out->reason))
        return;
    out->applied = true;
    out->reason = SyncReason_None;
    out->source = "remote_breaks";
    const bool same = b.enabled == r.breaks.enabled && (r.active || !b.enabled) && (!b.enabled || (b.interval_min == r.breaks.interval_min &&
                                                                       b.pause_min == r.breaks.pause_min));
    if (same) return;
    if (!write_file(RULES_JSON, text, len)) {
        out->applied = false;
        out->reason = SyncReason_Busy;
        return;
    }
    out->changed = true;
    // What is armed starts again from the new setting, the state tells it now.
    sync_rules_parse(&g_rules, text, len);
    sync_breaks_reset(&g_breaks);
    g_rules_at = 0;
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "breaks", "%s (every %d min, %d min pause)", b.enabled ? "set" : "off", (int)b.interval_min, (int)b.pause_min);
}

// An order for the weekly budget (week_budget): rules.json's `week_budget_min`
// is rewritten, and the rules turned on or off with it (rules_switch).
static void exec_week_budget(const SyncIntent *in, SyncOutcome *out)
{
    out->applied = false;
    if (!RULES_JSON[0]) {
        out->reason = SyncReason_NoRules;
        return;
    }
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    if (!r.valid) {
        out->reason = SyncReason_NoRules;
        return;
    }
    static char text[SYNC_RULES_FILE_MAX];
    size_t len = 0;
    static char own[SYNC_RULES_FILE_MAX];
    size_t own_len = 0;
    out->reason = SyncReason_Busy;
    if (!sync_rules_set_week_budget(g_text, n, in->minutes, own, sizeof(own), &own_len) ||
        !rules_switch(&r, in->minutes || r.breaks.enabled, own, own_len, text, sizeof(text), &len, &out->reason))
        return;
    out->applied = true;
    out->reason = SyncReason_None;
    out->source = "remote_week_budget";
    ALOG(BL_LOG_DEBUG, "week", "order: budget %d min (was %d)", (int)in->minutes, (int)r.week_budget_min);
    if (in->minutes == r.week_budget_min && (r.active || !in->minutes)) return;
    if (!write_file(RULES_JSON, text, len)) {
        out->applied = false;
        out->reason = SyncReason_Busy;
        return;
    }
    out->changed = true;
    // The next reading applies it (the week to hold, the state); the state tells the number now.
    sync_rules_parse(&g_rules, text, len);
    memset(&g_week_view, 0, sizeof(g_week_view));
    g_rules_at = 0;
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "week", "budget %s (%d min)", in->minutes ? "set" : "off", (int)in->minutes);
}

// What the rules (g_rules) see now: the day, the play time, and for the weekly
// budget the ledger and the play log. `date` (its text) lives as long as `in`.
// The day and this console's own count of it: all the common time needs.
// Returns whether the clock was read (`posix`, the user clock).
static bool rules_input_day(const PtSample *sample, char date[11], SyncRulesInput *in, u64 *posix)
{
    memset(in, 0, sizeof(*in));
    today_text(date, &in->weekday);
    in->date = date;
    in->spent_ok = R_SUCCEEDED(sample->session_rc) && R_SUCCEEDED(sample->spent_rc);
    in->spent_s = (uint32_t)(sample->spent_ns / 1000000000ULL);
    LocalTime lt;
    const bool clock_ok = time_local_now(posix, &lt);
    if (clock_ok) in->day_s = lt.hour * 3600u + lt.minute * 60u + lt.second + 1u;   // never 0, which is "not known"
    return clock_ok;
}

static void rules_input(uint64_t now, const PtState *pt, const PtSample *sample, char date[11], SyncRulesInput *in)
{
    const bool console_ok = pt->fw_supported && pt->valid;
    u64 posix = 0;
    const bool clock_ok = rules_input_day(sample, date, in, &posix);
    // Extra time given today stays on top of the rules (it is put back at midnight).
    if (date[0] && in->weekday >= 0 && g_records.extra_weekday == in->weekday && !strcmp(g_records.extra_date, date) &&
        g_records.extra_base != PT_DAY_NOLIMIT && g_records.extra_value > g_records.extra_base)
        in->extra_min = (uint16_t)(g_records.extra_value - g_records.extra_base);
    // The weekly budget: what was played, by the ledger and by the play log.
    const bool budget = g_rules.active && g_rules.week_budget_min;
    if (budget) {
        if (!g_ledger_read) {
            const size_t m = read_file(WEEK_LEDGER, g_text, sizeof(g_text));
            sync_week_ledger_parse(&g_ledger, m ? g_text : "", m);
            g_ledger_read = true;
        }
        if (clock_ok && date[0] && clock_is_right((int64_t)posix) && sync_week_ledger_forget_after(&g_ledger, date)) {
            ALOG(BL_LOG_INFO, "week", "ledger: days after %s forgotten, noted while the clock was ahead", date);
            ledger_save(now);
        }
        if (in->spent_ok && date[0] && !sync_rules_spent_of_yesterday(in)) {
            const SyncWeekNote note = sync_week_ledger_note(&g_ledger, date, in->spent_s);
            if (note != SyncWeekNote_Same) {
                g_ledger_dirty = true;
                ALOG(note == SyncWeekNote_NewDate ? BL_LOG_INFO : BL_LOG_DEBUG, "week", "ledger %s: %s, %u s spent",
                     note == SyncWeekNote_NewDate ? "new day" : "updated", date, (unsigned)in->spent_s);
            }
            if (g_ledger_dirty && (note == SyncWeekNote_NewDate || !g_ledger_saved_at ||
                                   now - g_ledger_saved_at >= LEDGER_SAVE_EVERY_MS))
                ledger_save(now);
        }
        read_activity(now, false);
        // A read from before midnight counts today as yesterday: read again.
        if (g_activity_ok && in->weekday >= 0 && g_day_wday[0] != in->weekday) read_activity(now, true);
        in->ledger = &g_ledger;
        in->journal_ok = g_activity_ok && date[0] && (in->weekday < 0 || g_day_wday[0] == in->weekday);
        for (int k = 0; k < SYNC_WEEK_JOURNAL_DAYS; k++) {
            uint32_t s = 0;
            for (size_t i = 0; i < g_n_totals; i++) s += g_totals[i].day_s[k];
            in->journal_s[k] = s;
        }
        in->console = console_ok ? pt->day_min : NULL;
    }
    // The pauses need the console only warning at the limit, with its alarm on
    // (1458): else it would stop the game at each pause, or say nothing. The
    // user clock, which keeps going while the console sleeps, tells a pause.
    in->breaks_ok = console_ok && pt->alarm_only && pt->alarm_disabled_valid && !pt->alarm_disabled;
    if (in->breaks_ok && clock_ok) in->at_s = posix;
}

// ---- the limits an order gives, while the rules are on (sync_exec's take_days) ----

static char      g_taken_text[SYNC_RULES_FILE_MAX];   // rules.json before them, to put back
static size_t    g_taken_len;                          // 0: the file was not rewritten
static uint8_t   g_taken_mask;
static uint16_t  g_taken_held[7];

// The week the parent set takes the days, and the console gets what the rules
// leave of them now, as the next reading would work it out.
static bool take_days(void *ctx, uint16_t days[7], uint8_t mask)
{
    (void)ctx;
    g_taken_len = 0;
    g_taken_mask = mask;
    memcpy(g_taken_held, days, sizeof(g_taken_held));
    if (!RULES_JSON[0]) return true;
    rules_state_load();
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    sync_rules_parse(&g_rules, g_text, n);
    if (!g_rules.valid || !g_rules.active) return true;   // no rule holds the console: as given
    const SyncRules was = g_rules;
    sync_rules_take_days(&g_rules, days, mask);
    if (memcmp(was.nominal, g_rules.nominal, sizeof(was.nominal))) {
        static char text[SYNC_RULES_FILE_MAX];
        size_t len = 0;
        if (n > sizeof(g_taken_text) || !sync_rules_set_week(g_text, n, g_rules.nominal, true, text, sizeof(text), &len)) {
            g_rules = was;
            return false;
        }
        memcpy(g_taken_text, g_text, n);
        if (!write_file(RULES_JSON, text, len)) {
            ALOG(BL_LOG_WARN, "rules", "the week an order gives could not be saved: refused");
            g_rules = was;
            return false;
        }
        g_taken_len = n;
    }
    static PtState pt;
    static PtSample sample;
    pctl_play_timer_query(&pt);
    pctl_play_timer_sample(&sample);
    char date[11];
    SyncRulesInput in;
    rules_input(bl_now_ms(), &pt, &sample, date, &in);
    common_cached(&in, date);
    in.console = NULL;                  // a new limit: nothing on the console to spare a write for
    SyncBreaksState breaks = g_breaks;  // only looked at: the next reading moves it
    uint16_t effective[7];
    sync_rules_effective(&g_rules, &in, &breaks, effective);
    for (int d = 0; d < 7; d++)
        if ((mask & (1u << d)) && effective[d] < days[d]) days[d] = effective[d];
    memcpy(g_taken_held, days, sizeof(g_taken_held));
    ALOG(BL_LOG_DEBUG, "rules", "order's days (mask 0x%x) kept as the parent's week, held at %d,%d,%d,%d,%d,%d,%d", (unsigned)mask,
         (int)days[0], (int)days[1], (int)days[2], (int)days[3], (int)days[4], (int)days[5], (int)days[6]);
    g_time_news = true;   // a linked console is told at once, not at the next look
    return true;
}

static bool parent_today(void *ctx, uint16_t console, uint16_t *limit)
{
    (void)ctx;
    char today[11];
    int wd = -1;
    today_text(today, &wd);
    if (!RULES_JSON[0]) return false;
    rules_state_load();
    SyncRules r;
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    sync_rules_parse(&r, g_text, n);
    if (!sync_rules_holds(&r, &g_rules_state, wd, console)) return false;
    *limit = r.nominal[wd];
    ALOG(BL_LOG_DEBUG, "rules", "today is held at %d min by the rules: the parent's limit is %d", (int)console, (int)*limit);
    return true;
}

static void days_done(void *ctx, bool written)
{
    (void)ctx;
    if (written) {
        sync_rules_held(&g_rules_state, &g_rules, g_taken_held, g_taken_mask);
        if (g_rules.valid) rules_state_save();
        sync_engine_state_changed(&g_engine);   // the profile in effect, even with the limits as they were
    } else if (g_taken_len) {
        ALOG(BL_LOG_WARN, "rules", "the console kept its limits: the parent's week put back");
        if (!write_file(RULES_JSON, g_taken_text, g_taken_len)) ALOG(BL_LOG_ERROR, "rules", "rules.json not put back");
        sync_rules_parse(&g_rules, g_taken_text, g_taken_len);
    }
}

// ---- the play-time settings the linked consoles keep the same ----
//
// As soon as this console is linked, what the parent sets for the play time
// (the limit of each day, the weekly limit, the pauses, the bedtime) on any
// console of the group is the whole group's (sync_time.h): this console tells
// its own in its card with a revision, takes a linked console's higher one,
// and tells a change made here as a revision above every one it has seen. The
// day's limits are rules.json's week (the parent's), which the group needs: a
// linked console without the file gets it from the limits it holds, and has
// its rules turned on. Looked at every minute, when a linked console's card
// comes, and when PlayGuard saves or leaves the screen. While PlayGuard is on
// screen nothing is written (rules.json and the console are its own): a change
// made there is told at once, the group's is taken when it leaves.
#define TIME_EVERY_MS 60000ULL
static uint64_t g_time_at;
static bool     g_time_cleaned;        // no group: the record was removed
static bool     g_time_bed_refused;    // this console could not hold the group's bedtime: its own is no longer told
static bool     g_time_mode_refused, g_time_alarm_refused;   // the same for what it does when the time is up, and its alarm
static bool     g_time_front_said, g_time_unreadable_said, g_time_newer_said;
static char     g_time_last[32];       // the last failure logged, not said again every minute

static uint16_t time_wire(uint16_t day)
{
    return day < SYNC_TIME_NOLIMIT ? day : SYNC_TIME_NOLIMIT;
}

static void time_state_save(void)
{
    char out[SYNC_TIME_STATE_MAX];
    const size_t n = sync_time_state_write(&g_time_state, out, sizeof(out));
    if (!n) {
        if (!g_time_newer_said)
            ALOG(BL_LOG_WARN, "time", "the record of the play-time settings is of a newer version or does not fit: kept in memory only, a restart tells this console's settings again");
        g_time_newer_said = true;
        return;
    }
    if (!write_file(TIME_STATE, out, n)) ALOG(BL_LOG_ERROR, "time", "the record could not be saved (%u B): after a restart a change made meanwhile on another console may be told as this console's", (unsigned)n);
    else ALOG(BL_LOG_DEBUG, "time", "record saved (%u B): revision %u", (unsigned)n, (unsigned)g_time_state.last.rev);
}

// What the console holds that only it can tell: the bedtime of each day, what
// it does when the time is up, and whether its alarm sounds. What it could not
// hold for the group is no longer told.
static void time_console(const PtState *pt, SyncTime *t)
{
    if (!pt->fw_supported) return;
    if (pt->alarm_disabled_valid && !g_time_alarm_refused) t->alarm_off = pt->alarm_disabled;
    if (!pt->valid) return;
    bool any = false;
    uint8_t on = 0;
    uint16_t start[7], end[7];
    for (int d = 0; d < 7; d++) {
        const PtBedtime *b = &pt->bed[d];
        if (b->on) on |= (uint8_t)(1u << d);
        start[d] = (uint16_t)(b->hour * 60 + b->minute);
        end[d] = b->end_hour < 24 && b->end_minute < 60 ? (uint16_t)(b->end_hour * 60 + b->end_minute) : SYNC_TIME_END_UNKNOWN;
        any = any || b->on || pt->day_min[d] != PT_DAY_NOLIMIT;
    }
    if (!g_time_bed_refused) sync_time_set_bed_days(t, on, start, end);
    // With neither a limit nor a bedtime the console cannot be set to one or the other: nothing to tell.
    if (any && !g_time_mode_refused) t->warn_only = pt->alarm_only;
}

// What this console holds now: rules.json's week, weekly limit and pauses, the
// console's bedtime. A linked console without rules.json gets one from its
// limits; one whose rules are off has them turned on (the common time is a
// rule). false: not readable now (said in the journal), tried again later.
static bool time_local(bool app_front, SyncTime *local)
{
    sync_time_clear(local);
    rules_state_load();
    size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    SyncRules r;
    sync_rules_parse(&r, g_text, n);
    static PtState pt;
    bool pt_read = false;
    if (!r.valid && n) {
        if (!g_time_unreadable_said)
            ALOG(BL_LOG_WARN, "time", "rules.json is not readable or of a newer version (%u B): left alone, this console's play-time settings do not follow the group", (unsigned)n);
        g_time_unreadable_said = true;
        return false;
    }
    g_time_unreadable_said = false;
    if ((!r.valid || !r.active) && app_front) {
        if (!g_time_front_said) ALOG(BL_LOG_DEBUG, "time", "rules.json is %s and PlayGuard is open: its own to write, looked at again when it saves or leaves", r.valid ? "off" : "absent");
        g_time_front_said = true;
        return false;
    }
    if (!r.valid || !r.active) {
        static char text[SYNC_RULES_FILE_MAX];
        size_t len = 0;
        if (!r.valid) {
            // The week the console holds is the parent's: the file starts from it.
            const char *was = phase("the play-time settings (pctl)");
            pctl_play_timer_query(&pt);
            phase(was);
            pt_read = true;
            if (!pt.fw_supported || !pt.valid) {
                ALOG(BL_LOG_DEBUG, "time", "no rules.json and the console's limits cannot be read (%s): nothing to tell yet", pt.fw_supported ? "read failed" : "firmware");
                return false;
            }
            uint16_t week[7];
            sync_exec_parent_week(&pt, &g_records, week);
            const int m = snprintf(text, sizeof(text), "{\"schema\":%d,\"active\":true,\"nominal\":[%u,%u,%u,%u,%u,%u,%u]}", SYNC_RULES_SCHEMA,
                                   (unsigned)time_wire(week[0]), (unsigned)time_wire(week[1]), (unsigned)time_wire(week[2]), (unsigned)time_wire(week[3]),
                                   (unsigned)time_wire(week[4]), (unsigned)time_wire(week[5]), (unsigned)time_wire(week[6]));
            len = m > 0 && (size_t)m < sizeof(text) ? (size_t)m : 0;
        } else {
            SyncReason why = SyncReason_Busy;
            if (!rules_switch(&r, true, g_text, n, text, sizeof(text), &len, &why)) {
                ALOG(BL_LOG_DEBUG, "time", "the rules could not be turned on (%s): tried again later", sync_reason_name(why));
                return false;
            }
        }
        if (!len || !write_file(RULES_JSON, text, len)) {
            ALOG(BL_LOG_ERROR, "time", "rules.json could not be written (%u B): this console's limits stay its own, tried again later", (unsigned)len);
            return false;
        }
        ALOG(BL_LOG_INFO, "time", "this console is linked: rules.json %s, the week the console holds taken as the parent's", r.valid ? "turned on" : "made");
        sync_rules_parse(&r, text, len);
        if (!r.valid || !r.active) return false;
        g_rules_at = 0;   // the rules look at it now
    }
    g_time_front_said = false;
    local->set = true;
    for (int d = 0; d < 7; d++) local->days[d] = time_wire(r.nominal[d]);
    local->week_budget_min = r.week_budget_min;
    local->week_first_day = (uint8_t)(r.week_first_day >= 0 && r.week_first_day <= 6 ? r.week_first_day : 1);
    local->breaks = r.breaks.enabled;
    local->break_interval_min = r.breaks.enabled ? (uint16_t)r.breaks.interval_min : 0;
    local->break_pause_min = r.breaks.enabled ? (uint16_t)r.breaks.pause_min : 0;
    if (app_front) {
        // The console is PlayGuard's to read: what was last known of it stands until it leaves.
        if (g_time_state.known) sync_time_fill(local, &g_time_state.last);
    } else {
        if (!pt_read) {
            const char *was = phase("the play-time settings (pctl)");
            pctl_play_timer_query(&pt);
            phase(was);
        }
        time_console(&pt, local);
    }
    ALOG(BL_LOG_VERBOSE, "time", "this console: when the time is up %s, alarm %s", local->warn_only < 0 ? "not told" : local->warn_only ? "a warning only" : "software suspended",
         local->alarm_off < 0 ? "not told" : local->alarm_off ? "off" : "on");
    ALOG(BL_LOG_VERBOSE, "time", "this console holds: days %u,%u,%u,%u,%u,%u,%u, weekly limit %u min (week from day %u), pauses %s (%u/%u), bedtime %s (%u to %u)%s",
         (unsigned)local->days[0], (unsigned)local->days[1], (unsigned)local->days[2], (unsigned)local->days[3], (unsigned)local->days[4], (unsigned)local->days[5],
         (unsigned)local->days[6], (unsigned)local->week_budget_min, (unsigned)local->week_first_day, local->breaks ? "on" : "off", (unsigned)local->break_interval_min,
         (unsigned)local->break_pause_min, local->bed < 0 ? "not told" : local->bed == SYNC_TIME_BED_BY_DAY ? "by day" : local->bed ? "on" : "off", (unsigned)local->bed_start, (unsigned)local->bed_end,
         app_front ? ", PlayGuard open" : "");
    return true;
}

// Why the console did not take a setting, said once per reason.
static void time_refused(const char *what, SyncReason why)
{
    char now[32];
    snprintf(now, sizeof(now), "%.12s:%.18s", what, sync_reason_name(why));
    if (!strcmp(now, g_time_last)) return;
    snprintf(g_time_last, sizeof(g_time_last), "%s", now);
    ALOG(BL_LOG_WARN, "time", "the group's %s could not be written on this console (%s): tried again every minute", what, sync_reason_name(why));
}

// The group's bedtime, where both tell one: the days that differ, those that
// share one bedtime written together. A console that cannot hold it keeps its
// own, and stops telling it.
static void time_apply_bedtime(const SyncTime *set, const SyncTime *local, const char *from)
{
    bool on[7], lon[7];
    uint16_t start[7], end[7], lstart[7], lend[7];
    uint8_t todo = 0;
    for (int d = 0; d < 7; d++) {
        if (!sync_time_bed_day(set, d, &on[d], &start[d], &end[d]) || !sync_time_bed_day(local, d, &lon[d], &lstart[d], &lend[d])) return;
        if (on[d] != lon[d] || (on[d] && (start[d] != lstart[d] || (end[d] != SYNC_TIME_END_UNKNOWN && end[d] != lend[d])))) todo |= (uint8_t)(1u << d);
    }
    if (!todo) return;
    const uint8_t changed = todo;
    while (todo) {
        int first = 0;
        while (!((todo >> first) & 1u)) first++;
        uint8_t mask = 0;
        for (int d = first; d < 7; d++)
            if (((todo >> d) & 1u) && on[d] == on[first] && (!on[d] || (start[d] == start[first] && end[d] == end[first]))) mask |= (uint8_t)(1u << d);
        todo &= (uint8_t)~mask;
        SyncIntent in;
        SyncOutcome out;
        memset(&in, 0, sizeof(in));
        sync_outcome_init(&out);
        in.mask = mask;
        if (!on[first]) {
            in.kind = SyncIntent_BedtimeEnabled;
            in.on = false;
        } else {
            in.kind = SyncIntent_Bedtime;
            in.hour = (uint8_t)(start[first] / 60);
            in.minute = (uint8_t)(start[first] % 60);
        }
        exec_as(&in, false, true, &out);
        bool ok = out.applied;
        out.source = "group";
        if (ok && out.changed) append_event("group_bedtime", from, &out);
        if (ok && on[first] && end[first] != SYNC_TIME_END_UNKNOWN) {
            sync_outcome_init(&out);
            in.kind = SyncIntent_BedtimeEnd;
            in.hour = (uint8_t)(end[first] / 60);
            in.minute = (uint8_t)(end[first] % 60);
            exec_as(&in, false, true, &out);
            ok = out.applied;
            out.source = "group";
            if (ok && out.changed) append_event("group_bedtime_end", from, &out);
        }
        if (!ok) {
            g_time_bed_refused = true;
            ALOG(BL_LOG_WARN, "time", "the group's bedtime could not be written on this console (%s): it keeps its own, which it no longer tells the group", sync_reason_name(out.reason));
            return;
        }
        ALOG(BL_LOG_DEBUG, "time", "bedtime of days 0x%x written: %s (%u to %u)", (unsigned)mask, on[first] ? "on" : "off", (unsigned)start[first], (unsigned)end[first]);
    }
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "time", "the group's bedtime written (days 0x%x)", (unsigned)changed);
}

static void time_apply_alarm(const SyncTime *set, const SyncTime *local, const char *from)
{
    if (local->alarm_off < 0 || set->alarm_off == local->alarm_off) return;
    SyncIntent in;
    SyncOutcome out;
    memset(&in, 0, sizeof(in));
    sync_outcome_init(&out);
    in.kind = SyncIntent_Alarm;
    in.on = set->alarm_off == 0;
    exec_as(&in, false, true, &out);
    if (!out.applied) {
        g_time_alarm_refused = true;
        ALOG(BL_LOG_WARN, "time", "the group's \"time's up\" alarm could not be written on this console (%s): it keeps its own", sync_reason_name(out.reason));
        return;
    }
    out.source = "group";
    if (out.changed) append_event("group_alarm", from, &out);
    sync_engine_state_changed(&g_engine);
    ALOG(BL_LOG_INFO, "time", "the group's \"time's up\" alarm written: %s", in.on ? "on" : "off");
}

// The console and rules.json take `set` (the group's), from what they hold
// (`local`). `from`: the console it comes from ("" for the stricter of
// several), for PlayGuard's history. false: not done, tried again.
static bool time_apply(const SyncTime *set, const SyncTime *local, const char *from)
{
    // The limits of the days: the parent's week, as an order gives it (rules.json's week takes them, the console what the rules leave).
    if (memcmp(set->days, local->days, sizeof(set->days))) {
        SyncIntent in;
        memset(&in, 0, sizeof(in));
        in.kind = SyncIntent_LimitsWeek;
        in.mask = 0x7F;
        for (int d = 0; d < 7; d++) in.days[d] = set->days[d] < SYNC_TIME_NOLIMIT ? set->days[d] : PT_DAY_NOLIMIT;
        SyncOutcome out;
        sync_outcome_init(&out);
        exec_as(&in, true, true, &out);
        if (!out.applied) {
            time_refused("limits", out.reason);
            return false;
        }
        out.source = "group";
        if (out.changed) append_event("group_limits", from, &out);
        g_rules_at = 0;
        ALOG(BL_LOG_INFO, "time", "the group's limits written: %u,%u,%u,%u,%u,%u,%u min (were %u,%u,%u,%u,%u,%u,%u)", (unsigned)set->days[0], (unsigned)set->days[1],
             (unsigned)set->days[2], (unsigned)set->days[3], (unsigned)set->days[4], (unsigned)set->days[5], (unsigned)set->days[6], (unsigned)local->days[0],
             (unsigned)local->days[1], (unsigned)local->days[2], (unsigned)local->days[3], (unsigned)local->days[4], (unsigned)local->days[5], (unsigned)local->days[6]);
    }
    // The weekly limit, its first day and the pauses: rules.json's.
    const bool budget = set->week_budget_min != local->week_budget_min;
    const bool first = set->week_budget_min && set->week_first_day != local->week_first_day;
    const bool breaks = set->breaks != local->breaks ||
                        (set->breaks && (set->break_interval_min != local->break_interval_min || set->break_pause_min != local->break_pause_min));
    if (budget || first || breaks) {
        static char a[SYNC_RULES_FILE_MAX], b[SYNC_RULES_FILE_MAX];
        size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
        if (n >= sizeof(a)) n = 0;
        memcpy(a, g_text, n);
        bool ok = n > 0;
        char *cur = a, *next = b;
        if (ok && budget) {
            size_t m = 0;
            ok = sync_rules_set_week_budget(cur, n, set->week_budget_min, next, SYNC_RULES_FILE_MAX, &m);
            n = m;
            char *t = cur; cur = next; next = t;
        }
        if (ok && first) {
            size_t m = 0;
            ok = sync_rules_set_week_first_day(cur, n, set->week_first_day, next, SYNC_RULES_FILE_MAX, &m);
            n = m;
            char *t = cur; cur = next; next = t;
        }
        if (ok && breaks) {
            SyncBreaks br;
            memset(&br, 0, sizeof(br));
            br.enabled = set->breaks;
            br.interval_min = set->break_interval_min;
            br.pause_min = set->break_pause_min;
            size_t m = 0;
            ok = sync_rules_set_breaks(cur, n, set->breaks ? &br : NULL, next, SYNC_RULES_FILE_MAX, &m);
            n = m;
            char *t = cur; cur = next; next = t;
        }
        if (!ok || !write_file(RULES_JSON, cur, n)) {
            time_refused("weekly limit and pauses", SyncReason_Busy);
            return false;
        }
        sync_rules_parse(&g_rules, cur, n);
        if (breaks) sync_breaks_reset(&g_breaks);
        if (budget || first) memset(&g_week_view, 0, sizeof(g_week_view));
        g_rules_at = 0;
        sync_engine_state_changed(&g_engine);
        ALOG(BL_LOG_INFO, "time", "the group's weekly limit %u min (week from day %u) and pauses %s (every %u min, %u min) written to rules.json", (unsigned)set->week_budget_min,
             (unsigned)set->week_first_day, set->breaks ? "on" : "off", (unsigned)set->break_interval_min, (unsigned)set->break_pause_min);
    }
    time_apply_bedtime(set, local, from);
    // What the console does when the time is up, and its alarm: an alarm is
    // turned on before the mode changes, and off after (a console that only
    // warns must keep it, one that suspends need not).
    if (set->alarm_off == 0) time_apply_alarm(set, local, from);
    bool limited = set->bed == 1 || set->bed == SYNC_TIME_BED_BY_DAY;
    for (int d = 0; d < 7; d++) limited = limited || set->days[d] < SYNC_TIME_NOLIMIT;
    if (limited && set->warn_only >= 0 && set->warn_only != local->warn_only && !g_time_mode_refused) {
        SyncIntent in;
        SyncOutcome out;
        memset(&in, 0, sizeof(in));
        sync_outcome_init(&out);
        in.kind = SyncIntent_WarnOnly;
        in.on = set->warn_only == 1;
        exec_as(&in, false, true, &out);
        if (!out.applied) {
            g_time_mode_refused = true;
            ALOG(BL_LOG_WARN, "time", "the group's choice for when the time is up could not be written on this console (%s): it keeps its own", sync_reason_name(out.reason));
        } else {
            ALOG(BL_LOG_INFO, "time", "when the time is up, the group's choice: %s", in.on ? "a warning only" : "the software is suspended");
        }
    }
    if (set->alarm_off == 1) time_apply_alarm(set, local, from);
    g_time_last[0] = '\0';
    return true;
}

static void time_tick(uint64_t now, bool app_front)
{
    if (!g_module_on || g_stopped || !RULES_JSON[0] || !TIME_STATE[0]) return;
    if (!sync_group_active(&g_group)) {
        // Linked to none: this console's settings are its own again, nothing is kept of the group's.
        if (g_time_state.known || !g_time_cleaned) {
            if (remove(TIME_STATE) == 0 || g_time_state.known)
                ALOG(BL_LOG_INFO, "time", "this console is linked to none: its play-time settings are its own, the record is removed");
            sync_time_state_clear(&g_time_state);
            g_time_state_read = true;
            g_time_cleaned = true;
            g_time_bed_refused = g_time_mode_refused = g_time_alarm_refused = false;
        }
        g_time_asked = false;
        g_time_news = false;
        return;
    }
    if (!g_time_news && !g_time_asked && g_time_at && now - g_time_at < TIME_EVERY_MS) return;
    g_time_at = now ? now : 1;
    g_time_news = false;
    g_time_cleaned = false;
    if (!g_time_state_read) {
        char text[SYNC_TIME_STATE_MAX];
        const size_t m = read_file(TIME_STATE, text, sizeof(text));
        sync_time_state_parse(&g_time_state, m ? text : "", m);
        g_time_state_read = true;
        ALOG(BL_LOG_DEBUG, "time", "record read (%u B): %s, revision %u", (unsigned)m, g_time_state.known ? "known" : g_time_state.newer ? "of a newer version" : "none",
             (unsigned)g_time_state.last.rev);
    }
    SyncTime local;
    if (!time_local(app_front, &local)) return;

    // What the linked consoles of this group tell.
    const SyncTime *others[SYNC_GROUP_MEMBERS_MAX];
    const char *ids[SYNC_GROUP_MEMBERS_MAX];
    size_t n = 0;
    for (size_t i = 0; i < g_group.n_members; i++) {
        if (g_group.members[i].state != SyncMember_Linked) continue;
        const SyncGroupPeer *q = sync_group_peer(&g_peers, g_group.members[i].id);
        const bool told = q && q->card && !strcmp(q->group.id, g_group.id) && q->group.time.set;
        ALOG(BL_LOG_VERBOSE, "time", "console ..%s: %s (revision %u)", SYNC_GROUP_TAIL(g_group.members[i].id),
             told ? "tells its play-time settings" : !q || !q->card ? "card not read yet" : "tells none (an older version, or it cannot read its own)",
             (unsigned)(told ? q->group.time.rev : 0));
        if (!told) continue;
        ids[n] = q->id;
        others[n++] = &q->group.time;
    }
    SyncTimePlan plan;
    sync_time_plan(&local, &g_time_state, others, n, g_time_asked, &plan);
    ALOG(BL_LOG_DEBUG, "time", "%s: this console at revision %u%s, %u linked console(s) telling theirs, revision %u to hold%s", sync_time_act_name(plan.act),
         (unsigned)(g_time_state.known ? g_time_state.last.rev : 0), g_time_state.known ? "" : " (nothing told yet)", (unsigned)n, (unsigned)plan.set.rev,
         plan.write ? ", to be written here" : "");
    if (plan.act == SyncTimeAct_None) return;
    const char *from = plan.act == SyncTimeAct_Take && plan.from >= 0 ? ids[plan.from] : "";
    if (plan.write) {
        if (app_front) {
            // rules.json and the console are PlayGuard's while it is on screen.
            ALOG(BL_LOG_DEBUG, "time", "PlayGuard is open: the group's settings (revision %u) are written once it leaves; the lower limit of the day holds meanwhile", (unsigned)plan.set.rev);
            return;
        }
        if (!time_apply(&plan.set, &local, from)) return;
        if (g_time_bed_refused) plan.set.bed = -1;
        if (g_time_mode_refused) plan.set.warn_only = -1;
        if (g_time_alarm_refused) plan.set.alarm_off = -1;
    }
    const uint32_t was = g_time_state.known ? g_time_state.last.rev : 0;
    sync_time_done(&g_time_state, &plan);
    time_state_save();
    switch (plan.act) {
    case SyncTimeAct_Take:
        ALOG(BL_LOG_INFO, "time", "play-time settings taken from console ..%s: revision %u (was %u)%s", SYNC_GROUP_TAIL(from), (unsigned)plan.set.rev, (unsigned)was,
             plan.write ? "" : ", already the same here");
        break;
    case SyncTimeAct_Merge:
        ALOG(BL_LOG_WARN, "time", "linked consoles told different play-time settings at revision %u: the stricter of each is the group's, revision %u%s", (unsigned)was,
             (unsigned)plan.set.rev, plan.write ? ", written here" : "");
        break;
    default:
        ALOG(BL_LOG_INFO, "time", "%s: revision %u (was %u), the linked consoles take it", g_time_asked ? "this console asked for the link, its play-time settings are the group's"
                                                                                                  : "this console's play-time settings are told to the group",
             (unsigned)plan.set.rev, (unsigned)was);
        break;
    }
    g_time_asked = false;
    g_common_news = true;          // the day's limit may have moved
    g_group_view_dirty = true;     // PlayGuard's view tells the revision
    if (g_engine_on) sync_engine_group_changed(&g_engine);   // the card carries them
}

// PlayGuard is on screen: the rules are its own to apply, and the agent writes
// no limit. The group's common time is still worked out, published and written
// to sync/common.json at the same pace, so that PlayGuard's screen and Home
// Assistant follow what the other consoles play; the limit itself is written
// at the turn after PlayGuard leaves (g_rules_at is cleared then). Reads only:
// rules.json (are the rules there to hold it) and the console's own count.
static void common_front_tick(uint64_t now)
{
    SyncRules r;
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    sync_rules_parse(&r, g_text, n);
    static PtSample sample;
    const char *was = phase("the common time (pctl)");
    const uint64_t t0 = bl_now_ms();
    pctl_play_timer_sample(&sample);
    phase(was);
    char date[11];
    SyncRulesInput in;
    u64 posix = 0;
    rules_input_day(&sample, date, &in, &posix);
    const bool own_ok = in.spent_ok && !sync_rules_spent_of_yesterday(&in);
    ALOG(BL_LOG_VERBOSE, "common", "PlayGuard open: own count read in %u ms, %s (%u s, rc 0x%x/0x%x), rules.json %s", (unsigned)(bl_now_ms() - t0),
         own_ok ? "of today" : in.spent_ok ? "still yesterday's" : "NOT readable", (unsigned)in.spent_s, (unsigned)sample.session_rc, (unsigned)sample.spent_rc,
         !r.valid ? "absent or unreadable" : r.active ? "on" : "off");
    const bool applied = g_common.apply;
    const uint16_t limit = g_common.limit_min;
    common_tick(now, date, in.weekday, own_ok, in.spent_s, &r, NULL);
    if (g_common.apply && (!applied || g_common.limit_min != limit))
        ALOG(BL_LOG_DEBUG, "common", "PlayGuard is open: %u min told, the console's limit is written once it leaves", (unsigned)g_common.limit_min);
}

static void rules_tick(uint64_t now, bool app_front)
{
    if (!g_module_on || g_stopped || !RULES_JSON[0]) return;
    // PlayGuard open and no common time to tell (nor one to take back): nothing is read.
    if (app_front && !sync_group_active(&g_group) && g_common.status == SyncCommon_Off) return;
    if (g_rules_at && now - g_rules_at < SYNC_RULES_EVERY_MS && !common_due(now)) return;
    g_rules_at = now ? now : 1;
    if (app_front) {
        common_front_tick(now);
        return;
    }
    rules_state_load();
    const size_t n = read_file(RULES_JSON, g_text, sizeof(g_text));
    sync_rules_parse(&g_rules, g_text, n);
    // Nothing to apply, nothing of the agent's to put back: no read of the console.
    if (!g_rules.valid || (!g_rules.active && !rules_owns_any())) {
        ALOG(BL_LOG_VERBOSE, "rules", "nothing to do: rules.json %s%s", g_rules.valid ? "valid" : "absent or unreadable",
             g_rules.valid && !g_rules.active ? ", rules off" : "");
        // The common time is still told (Home Assistant, PlayGuard), without this console's own count.
        char today[11];
        int weekday = -1;
        today_text(today, &weekday);
        common_tick(now, today, weekday, false, 0, &g_rules, NULL);
        return;
    }
    ALOG(BL_LOG_VERBOSE, "rules", "tick: weekly budget %d min, breaks %s, rules %s", (int)g_rules.week_budget_min,
         g_rules.breaks.enabled ? "on" : "off", g_rules.active ? "active" : "off (limits put back)");

    static PtState pt;
    static PtSample sample;
    const char *was = phase("the rules (pctl)");
    const uint64_t t0 = bl_now_ms();
    pctl_play_timer_query(&pt);
    pctl_play_timer_sample(&sample);
    phase(was);
    const bool console_ok = pt.fw_supported && pt.valid;
    ALOG(console_ok ? BL_LOG_VERBOSE : BL_LOG_DEBUG, "rules", "console read in %u ms: %s, spent %u s (rc 0x%x/0x%x)",
         (unsigned)(bl_now_ms() - t0), console_ok ? "timer readable" : "timer NOT readable", (unsigned)(sample.spent_ns / 1000000000ULL),
         (unsigned)sample.session_rc, (unsigned)sample.spent_rc);

    char date[11];
    SyncRulesInput in;
    rules_input(now, &pt, &sample, date, &in);
    common_tick(now, date, in.weekday, in.spent_ok && !sync_rules_spent_of_yesterday(&in), in.spent_s, &g_rules, &in);
    uint16_t effective[7];
    sync_rules_effective(&g_rules, &in, &g_breaks, effective);
    {   // What the state tells of the week: played and left, once the budget is worked out.
        SyncWeekPlan wp;
        SyncWeekView view;
        memset(&view, 0, sizeof(view));
        if (sync_rules_week(&g_rules, &in, &wp)) {
            view.week_known = true;
            view.played_min = (int)(wp.played_week_s / 60);
            view.left_min = wp.left_min;
            // Each account's share of the week: the play log's days from the week's first date to today.
            int back = -1;
            if (g_activity_ok && g_n_accounts != SIZE_MAX && date[0] && wp.week_start[0] && sync_week_date_diff(wp.week_start, date, &back) &&
                back >= 0 && back < 7) {
                view.accounts_known = true;
                view.n_accounts = g_n_accounts < SYNC_WEEK_ACCOUNTS ? g_n_accounts : SYNC_WEEK_ACCOUNTS;
                for (size_t i = 0; i < view.n_accounts; i++) {
                    view.accounts[i].uid[0] = g_accounts[i].uid[0];
                    view.accounts[i].uid[1] = g_accounts[i].uid[1];
                    for (int k = 0; k <= back; k++) view.accounts[i].seconds += g_accounts[i].day_s[k];
                }
            }
            ALOG(BL_LOG_DEBUG, "week", "accounts: %s (%u account(s), %d day(s) of the week so far)", view.accounts_known ? "known" : "not known",
                 (unsigned)view.n_accounts, back + 1);
        }
        ALOG(BL_LOG_VERBOSE, "week", "view: %s, played %d min, %d min left", view.week_known ? "known" : "unknown", view.played_min, view.left_min);
        if (view.week_known != g_week_view.week_known || view.played_min != g_week_view.played_min ||
            view.left_min != g_week_view.left_min || view.accounts_known != g_week_view.accounts_known ||
            view.n_accounts != g_week_view.n_accounts || memcmp(view.accounts, g_week_view.accounts, sizeof(view.accounts))) {
            g_week_view = view;
            sync_engine_state_changed(&g_engine);
        }
    }
    if (g_breaks.last_event != SyncBreaksEvent_None && in.breaks_ok) {
        const SyncBreaksEvent ev = g_breaks.last_event;
        g_breaks.last_event = SyncBreaksEvent_None;
        ALOG(BL_LOG_INFO, "breaks", "%s", ev == SyncBreaksEvent_Paused ? "paused" : ev == SyncBreaksEvent_Continued ? "continued" : "new day");
    }
    SyncRulesPlan plan;
    sync_rules_plan(&g_rules, &g_rules_state, pt.day_min, console_ok, effective, &plan);
    if (in.common_ok && in.common_extra_min) {
        // The group's extra time lifts today above the parent's week: written
        // when the console holds what the rules keep without it.
        SyncRulesInput plain = in;
        plain.common_extra_min = 0;
        uint16_t base[7];
        sync_rules_effective(&g_rules, &plain, NULL, base);
        const bool before = plan.write;
        sync_rules_plan_common_extra(&g_rules, pt.day_min, console_ok, in.weekday, base, effective, &plan);
        ALOG(BL_LOG_VERBOSE, "rules", "group's extra time %u min: today %d min without it, %d with it, the console holds %d%s", (unsigned)in.common_extra_min,
             in.weekday >= 0 ? (int)base[in.weekday] : -1, in.weekday >= 0 ? (int)effective[in.weekday] : -1, in.weekday >= 0 ? (int)pt.day_min[in.weekday] : -1,
             plan.write && !before ? ": lifted" : "");
    }
    ALOG(BL_LOG_VERBOSE, "rules", "plan: %s (mask 0x%x), effective %d,%d,%d,%d,%d,%d,%d", plan.write ? "write" : "no write", (unsigned)plan.mask,
         (int)effective[0], (int)effective[1], (int)effective[2], (int)effective[3], (int)effective[4], (int)effective[5], (int)effective[6]);
    if (g_records.console_lock) sync_rules_plan_locked(&plan, pt.day_min);
    if (!plan.write) return;
    ALOG(BL_LOG_DEBUG, "rules", "writing: %s", plan.why);

    SyncIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.kind = SyncIntent_LimitsWeek;
    intent.mask = plan.mask;
    memcpy(intent.days, pt.day_min, sizeof(intent.days));
    for (int d = 0; d < 7; d++)
        if (plan.mask & (1u << d)) intent.days[d] = plan.days[d];
    SyncOutcome out;
    sync_outcome_init(&out);
    exec_with(&intent, false, &out);
    if (out.applied) {
        g_rules_last[0] = '\0';
        if (!out.changed) return;
        sync_rules_wrote(&g_rules_state, &g_rules, &plan);
        rules_state_save();
        sync_engine_state_changed(&g_engine);   // Home Assistant shows it now, not at the next poll
        ALOG(BL_LOG_INFO, "rules", "%s", plan.why);
    } else if (strcmp(g_rules_last, sync_reason_name(out.reason))) {
        snprintf(g_rules_last, sizeof(g_rules_last), "%s", sync_reason_name(out.reason));
        ALOG(BL_LOG_WARN, "rules", "not applied: %s", g_rules_last);
    }
}

static void reload(bool force)
{
    if (force) {   // PlayGuard saved: group.json and the play-time settings are read at the next turn, not at the next minute
        g_group_at = 0;
        g_time_news = true;
    }
    const bool conf_changed = force || mtime_of(CONF_PATH) != g_conf_mtime || mtime_of(LINK_PATH) != g_link_mtime;
    const SyncConf before = g_conf;
    if (conf_changed) {
        ALOG(BL_LOG_DEBUG, "conf", "reload%s: sync.conf or link.conf changed", force ? " (asked)" : "");
        load_conf();
    }
    ALOG(BL_LOG_VERBOSE, "conf", "reload%s: %s", force ? " (asked)" : "", conf_changed ? "sync.conf or link.conf changed" : "nothing changed");
    if (force || mtime_of(NRO_STATE) != g_nro_mtime) {
        // PlayGuard saved (it adopts the agent's records first): its view wins.
        const size_t n = read_file(NRO_STATE, g_text, sizeof(g_text));
        agent_nro_parse(&g_nro, n ? g_text : NULL, n);
        g_nro_mtime = mtime_of(NRO_STATE);
        if (g_nro.known) {
            g_records = g_nro.records;
            g_records_file.nro_save = g_nro.save;
            save_records();
        }
    }
    module_refresh();
    if (!conf_changed || !g_engine_on) return;
    // Another stream (TLS) needs another engine; else it reconnects if needed.
    if (before.tls != g_conf.tls || strcmp(before.ca_file, g_conf.ca_file)) {
        ALOG(BL_LOG_INFO, "link", "the stream changes (%s to %s): the engine starts again", before.tls ? "tls" : "tcp", g_conf.tls ? "tls" : "tcp");
        engine_stop();
        engine_start();
    } else {
        sync_engine_reconfigure(&g_engine, &g_conf);
    }
}

// The finished days not on the broker yet, from the oldest one on ("" none): a
// day that ended while the console was offline (or slept) goes out once it is
// back. The play log tells the last six.
#define DAY_RETRY_MS (60 * 1000ULL)
static char     g_final_from[11];
static uint64_t g_final_tried;

static void publish_finished_days(uint64_t now_ms, const char *today)
{
    if (!g_final_from[0]) return;
    if (!g_conf.publish_activity) {
        g_final_from[0] = '\0';
        return;
    }
    if (!sync_engine_online(&g_engine) || (g_final_tried && now_ms - g_final_tried < DAY_RETRY_MS)) return;
    g_final_tried = now_ms;
    int back = 0;
    if (!sync_week_date_diff(g_final_from, today, &back) || back < 1) {   // the clock was set back
        g_final_from[0] = '\0';
        return;
    }
    if (back >= SYNC_WEEK_JOURNAL_DAYS) back = SYNC_WEEK_JOURNAL_DAYS - 1;
    read_activity(now_ms, true);
    if (!g_activity_ok) return;
    const TimeRule *rule = time_console_rule();
    u64 now = 0;
    time_local_now(&now, NULL);
    for (; back >= 1; back--) {
        // The day as the date it was.
        char date[11] = "", sub[32];
        LocalTime t;
        if (!rule || !rule->to_local(rule->ctx, local_midnight(rule, now, back), &t)) return;
        date_of(&t, date);
        const size_t n = final_doc(back, date, g_doc, sizeof(g_doc));
        snprintf(sub, sizeof(sub), "activity/%s", date);
        const bool sent = !n || sync_engine_publish(&g_engine, sub, g_doc, n, true) == 0;
        ALOG(BL_LOG_DEBUG, "day", "finished day %s %s (%u B)", date, sent ? "published" : "not sent: tried again", (unsigned)n);
        memcpy(g_final_from, date, sizeof(g_final_from));
        if (!sent) return;
    }
    g_final_from[0] = '\0';
}

// The usual limit after extra time: at the new day, then again now and then
// while it could not be (all games blocked, a game in progress, the console
// not read).
#define EXTRA_RETRY_MS (5 * 60 * 1000ULL)
static uint64_t g_extra_tried;

static void put_extra_back(uint64_t now_ms, const char *today, int weekday, bool at_once)
{
    if (g_records.extra_weekday < 0 || !strcmp(g_records.extra_date, today) || !may_write()) return;
    if (!at_once && g_extra_tried && now_ms - g_extra_tried < EXTRA_RETRY_MS) return;
    g_extra_tried = now_ms;
    SyncExecCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.remote_timer_writes = true;   // putting the usual limit back is not a remote order
    ctx.weekday = weekday;
    ctx.today = today;
    ctx.rec = &g_records;
    screen_ctx(&ctx);
    core_set_read_only(false);
    SyncOutcome out;
    const char *was = phase("the usual limit put back (pctl)");
    const bool restored = sync_exec_restore_extra(&ctx, &out);
    phase(was);
    if (restored || out.records_changed) {
        if (out.records_changed) save_records();
        if (out.applied && out.changed) append_event("restore_extra", "", &out);
        ALOG(BL_LOG_INFO, "rules", "usual limit put back: %s", out.applied ? "done" : sync_reason_name(out.reason));
    }
}

// A bedtime turned off to close the "time's up" screen and not set again (a
// restart, a crash, a write that did not go through): set again at once at
// start, then every BEDTIME_RETRY_MS. Not a remote order.
#define BEDTIME_RETRY_MS (30 * 1000ULL)
static uint64_t g_bedtime_tried;

static void put_bedtime_back(uint64_t now_ms, const char *today, int weekday)
{
    if (!may_write()) return;
    if (g_bedtime_tried && now_ms - g_bedtime_tried < BEDTIME_RETRY_MS) return;
    g_bedtime_tried = now_ms;
    load_bedtime();
    if (!g_bedtime.off) return;
    SyncExecCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.weekday = weekday;
    ctx.today = today;
    ctx.rec = &g_records;
    ctx.save_records = save_records_first;
    screen_ctx(&ctx);
    core_set_read_only(false);
    SyncOutcome out;
    const char *was = phase("the bedtime set again (pctl)");
    sync_exec_restore_bedtime(&ctx, &out);
    phase(was);
    if (out.records_changed) save_records();
}

// A new local day: the finished one, and extra time put back (PlayGuard does
// both itself while it runs). With or without a broker.
static void new_day(uint64_t now_ms, bool app_front)
{
    char today[11];
    int weekday = -1;
    today_text(today, &weekday);
    if (!today[0]) return;
    const bool changed = strcmp(today, g_today) != 0;
    if (changed) {
        const bool first = !g_today[0];
        ALOG(first ? BL_LOG_DEBUG : BL_LOG_INFO, "day", "%s: %s%s", first ? "first date read" : "new day", today, app_front ? " (PlayGuard handles it)" : "");
        if (!first && !app_front && !g_final_from[0]) {
            memcpy(g_final_from, g_today, sizeof(g_final_from));
            g_final_tried = 0;
        }
        memcpy(g_today, today, sizeof(g_today));
    }
    if (app_front) return;
    publish_finished_days(now_ms, today);
    put_bedtime_back(now_ms, today, weekday);
    put_extra_back(now_ms, today, weekday, changed);
}

// A document PlayGuard pushed, in g_doc: taken again when the connection is
// lost on it (not when the broker does not take it, which would never end).
static void publish_doc(const char *sub, AgentDocInfo *info, size_t n)
{
    if (sync_engine_publish(&g_engine, sub, g_doc, n, true) == 0 || sync_engine_online(&g_engine)) return;
    mutexLock(&g_lock);
    agent_doc_unsent(info);
    mutexUnlock(&g_lock);
    ALOG(BL_LOG_DEBUG, "ipc", "%s not sent: kept for the next connection", sub);
}

// PlayGuard, its session open, left the foreground or came back to it. Behind
// the HOME menu it runs but takes no order and writes no rule, so the agent
// does, as when it is closed.
static void app_moved(bool front)
{
    if (front) {
        // The orders left waiting on the broker (policy ask) come again, to it.
        sync_engine_replay_orders(&g_engine);
    } else {
        uint32_t back[AGENT_ORDERS_MAX];
        g_rules_state_read = false;   // PlayGuard may have added the days it lowered
        g_rules_at = 0;
        reload(true);   // what PlayGuard saved as it left
        mutexLock(&g_lock);
        const size_t n = agent_take_unpopped(&g_shared, back, AGENT_ORDERS_MAX);
        mutexUnlock(&g_lock);
        for (size_t i = 0; i < n; i++) {
            ALOG(BL_LOG_DEBUG, "order", "#%u not taken by PlayGuard: it comes to the agent", (unsigned)back[i]);
            group_ask_drop(back[i]);
            sync_engine_order_requeue(&g_engine, back[i]);
        }
    }
    sync_engine_activity_changed(&g_engine);
}

static void hand_over(void)
{
    // Results PlayGuard sent, its requests, and what it pushed.
    AgentResult results[AGENT_ORDERS_MAX];
    uint32_t waiting[AGENT_ORDERS_MAX];
    size_t n_waiting = 0;
    mutexLock(&g_lock);
    const size_t n_results = agent_take_results(&g_shared, results, AGENT_ORDERS_MAX);
    const bool sync_now = g_shared.want_sync_now, want_reload = g_shared.want_reload;
    const bool session_changed = g_shared.session_changed, session = g_shared.app_session;
    const bool foreground_changed = g_shared.foreground_changed;
    g_shared.want_sync_now = g_shared.want_reload = g_shared.session_changed = g_shared.foreground_changed = false;
    const bool state_new = g_shared.state_info.fresh, activity_new = g_shared.activity_info.fresh;
    g_shared.state_info.fresh = g_shared.activity_info.fresh = false;
    char app_version[AGENT_VERSION_MAX];
    snprintf(app_version, sizeof(app_version), "%s", g_shared.app_version);
    mutexUnlock(&g_lock);

    if (n_results || sync_now || want_reload || session_changed || foreground_changed || state_new || activity_new)
        ALOG(BL_LOG_VERBOSE, "ipc", "hand-over: %u result(s)%s%s%s%s%s%s", (unsigned)n_results, sync_now ? ", sync now" : "",
             want_reload ? ", reload" : "", session_changed ? ", session changed" : "", foreground_changed ? ", foreground changed" : "",
             state_new ? ", state pushed" : "", activity_new ? ", activity pushed" : "");
    for (size_t i = 0; i < n_results; i++) {
        SyncOutcome o;
        sync_outcome_init(&o);
        ALOG(BL_LOG_DEBUG, "order", "#%u answered by PlayGuard: %s (%s), rc 0x%x", (unsigned)results[i].id,
             results[i].applied ? "applied" : "not applied", sync_reason_name((SyncReason)results[i].reason), (unsigned)results[i].rc);
        o.rc = results[i].rc;
        o.applied = results[i].applied;
        o.changed = results[i].changed;
        o.reason = (SyncReason)results[i].reason;
        o.relock_failed = results[i].relock_failed;
        group_answered(results[i].id, &o);
        sync_engine_order_done(&g_engine, results[i].id, &o);
    }
    if (want_reload) {
        // PlayGuard saved: sync.conf, the profiles, read-only mode.
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard saved its settings: read again");
        reload(true);
        if (g_engine_on) sync_engine_discovery_changed(&g_engine);
    }
    if (session_changed) {
        if (session) {
            ALOG(BL_LOG_INFO, "ipc", "PlayGuard opened (%s)", app_version);
            seen_note(true);
        } else {
            g_rules_state_read = false;   // PlayGuard may have added the days it lowered
            g_rules_at = 0;
            mutexLock(&g_lock);
            n_waiting = agent_take_closed(&g_shared, waiting, AGENT_ORDERS_MAX);
            mutexUnlock(&g_lock);
            for (size_t i = 0; i < n_waiting; i++) {
                SyncOutcome o;
                sync_outcome_init(&o);
                o.reason = SyncReason_Waiting;
                group_ask_drop(waiting[i]);
                ALOG(BL_LOG_DEBUG, "order", "#%u was with PlayGuard, which closed: it waits on the broker", (unsigned)waiting[i]);
                sync_engine_order_done(&g_engine, waiting[i], &o);
            }
            reload(true);   // what PlayGuard saved last
            ALOG(BL_LOG_INFO, "ipc", "PlayGuard closed");
            seen_note(false);
        }
        // The orders kept on the broker come again: to PlayGuard now that
        // it is there, or to the agent now that it is gone.
        sync_engine_replay_orders(&g_engine);
        sync_engine_state_changed(&g_engine);
        sync_engine_activity_changed(&g_engine);
    }
    if (foreground_changed) {
        mutexLock(&g_lock);
        const bool fg = g_shared.app_foreground;
        mutexUnlock(&g_lock);
        ALOG(BL_LOG_DEBUG, "ipc", "PlayGuard is %s", fg ? "in front" : "in the background");
        // Opened or closed in the same round: done above.
        if (!session_changed && session) app_moved(fg);
    }
    if (foreground_changed || state_new) sync_engine_state_changed(&g_engine);
    if (activity_new) sync_engine_activity_changed(&g_engine);
    if (sync_now) sync_engine_sync_now(&g_engine);

    // Names, the week and finished days, published as they come.
    if (!sync_engine_online(&g_engine)) return;
    size_t n;
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.names, &g_shared.names_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "names pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_activity ? "" : " (not published)");
    if (n && g_conf.publish_activity) publish_doc("names", &g_shared.names_info, n);
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.week, &g_shared.week_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "week pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_activity ? "" : " (not published)");
    if (n && g_conf.publish_activity) publish_doc("week", &g_shared.week_info, n);
    mutexLock(&g_lock);
    n = agent_take_doc(g_shared.games, &g_shared.games_info, g_doc, sizeof(g_doc));
    mutexUnlock(&g_lock);
    if (n) ALOG(BL_LOG_DEBUG, "ipc", "games pushed by PlayGuard: %u B%s", (unsigned)n, g_conf.publish_games ? "" : " (not published)");
    if (n && g_conf.publish_games) publish_doc("games", &g_shared.games_info, n);
    for (int i = 0; i < AGENT_FINALS; i++) {
        char sub[32] = "";
        n = 0;
        mutexLock(&g_lock);
        AgentFinal *f = &g_shared.finals[i];
        if (f->fresh && f->len < sizeof(g_doc)) {
            snprintf(sub, sizeof(sub), "activity/%s", f->date);
            memcpy(g_doc, f->doc, f->len);
            n = f->len;
            f->fresh = false;
        }
        mutexUnlock(&g_lock);
        // An empty document clears the day (PlayGuard drops the old ones, and
        // every one when play time is no longer published).
        if (sub[0]) ALOG(BL_LOG_DEBUG, "ipc", "%s pushed by PlayGuard: %u B%s", sub, (unsigned)n, n ? "" : " (clears the day)");
        if (sub[0] && (g_conf.publish_activity || !n) && sync_engine_publish(&g_engine, sub, g_doc, n, true) != 0 &&
            !sync_engine_online(&g_engine)) {
            mutexLock(&g_lock);
            // Unless another day took its place meanwhile.
            if (!strcmp(f->date, sub + sizeof("activity/") - 1)) f->fresh = true;
            mutexUnlock(&g_lock);
        }
    }
}

// The homebrews that relay through the agent (bl:link): their modules' order
// topics are subscribed to, and what they asked to publish goes out, a few
// per turn so the loop is not held up.
static void relay_pump(void)
{
    static uint64_t checked_at;
    if (bl_now_ms() - checked_at >= ACCESS_CHECK_MS) {
        checked_at = bl_now_ms();
        relay_access_check();
    }
    relay_clock();   // what the apps do between two turns is dated with it
    relay_journal();
    // Before anything goes out: a retained document is on the card before it
    // is on the broker.
    relay_access_save();
    SyncRelayModule open[AGENT_RELAY_SESSIONS];
    size_t n_open = 0;
    const bool online = sync_engine_online(&g_engine);
    for (int i = 0; i < AGENT_RELAY_SESSIONS; i++) {
        mutexLock(&g_lock);
        const bool got = agent_relay_module_at(&g_relay, i, open[n_open].name, sizeof(open[n_open].name),
                                               open[n_open].version, sizeof(open[n_open].version));
        open[n_open].session = agent_relay_session_at(&g_relay, i);
        mutexUnlock(&g_lock);
        if (got) n_open++;
    }
    static size_t seen_open = SIZE_MAX;
    if (n_open != seen_open) {
        seen_open = n_open;
        ALOG(BL_LOG_DEBUG, "relay", "%u homebrew(s) relay through the agent%s", (unsigned)n_open, online ? "" : " (offline)");
    }
    sync_engine_relay_sync(&g_engine, open, n_open);
    mutexLock(&g_lock);
    agent_relay_set_link(&g_relay, g_shared.console_id, online);
    mutexUnlock(&g_lock);
    if (!online) return;
    relay_clear_revoked();
    relay_empty_orders();
    for (int n = 0; n < 4; n++) {
        char topic[BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX];
        size_t len = 0;
        bool retained = false;
        mutexLock(&g_lock);
        // One that came since the save waits for it.
        const bool got = !g_relay.access.topics_dirty &&
                         agent_relay_take_publish(&g_relay, bl_now_ms(), topic, sizeof(topic), g_doc, sizeof(g_doc), &len, &retained);
        mutexUnlock(&g_lock);
        if (!got) break;
        ALOG(BL_LOG_DEBUG, "relay", "app=%.*s publish: %.60s, %u B%s", (int)strcspn(topic, "/"), topic, topic, (unsigned)len,
             retained ? ", retained" : "");
        if (sync_engine_publish_relay(&g_engine, topic, g_doc, len, retained) == 0 || sync_engine_online(&g_engine)) continue;
        // The connection was lost on it: it goes out once back.
        mutexLock(&g_lock);
        const bool kept = agent_relay_put_back(&g_relay, topic, g_doc, len, retained);
        mutexUnlock(&g_lock);
        ALOG(BL_LOG_DEBUG, "relay", "%.60s not sent: %s", topic, kept ? "kept for the next connection" : "a newer one waits");
        break;
    }
}

// ---- the cards on the screen ----

static uint64_t g_cards_read_at;

// What this snapshot says to the player. The cards keep their own watch: the
// events of the broker are not touched by them.
static void cards_feed(const SyncSnapshot *s)
{
    static SyncWatch watch;
    static SyncCards cards;
    if (!agent_cards_on()) {
        memset(&watch, 0, sizeof(watch));
        memset(&cards, 0, sizeof(cards));
        return;
    }
    g_cards_read_at = bl_now_ms();
    SyncNotice notices[SYNC_NOTICE_MAX];
    const size_t n_notices = sync_watch_step(&watch, s, notices);
    // Today's extra time: this console's, and the group's.
    int extra = g_common.extra_min;
    if (s->local_date && s->weekday >= 0 && g_records.extra_weekday == s->weekday && !strcmp(g_records.extra_date, s->local_date) &&
        g_records.extra_base != PT_DAY_NOLIMIT && g_records.extra_value > g_records.extra_base)
        extra += g_records.extra_value - g_records.extra_base;
    const bool alarm_on = !s->timer || !s->timer->alarm_disabled_valid || !s->timer->alarm_disabled;
    SyncCard out[SYNC_CARDS_MAX];
    const size_t n = sync_cards_step(&cards, notices, n_notices, s->local_date, extra, alarm_on, out);
    if (!n) return;
    // PlayGuard's words, read when there is something to say.
    static char file[1024];
    static SyncCardTexts texts;
    sync_cards_texts(&texts, file, read_file("sdmc:/" SYNC_CARDS_FILE, file, sizeof(file)));
    for (size_t i = 0; i < n; i++) {
        char title[SYNC_CARDS_TITLE_MAX], text[SYNC_CARDS_TEXT_MAX];
        sync_cards_words(&texts, &out[i], title, text);
        agent_cards_show(title, text, out[i].kind != SyncCard_Added);
    }
}

#define CARDS_EVERY_MS 30000u

// The engine reads the console only while the broker answers: without it, the
// cards still need a reading of their own.
static void cards_tick(uint64_t now, bool app_front)
{
    agent_cards_set(__atomic_load_n(&g_notify, __ATOMIC_RELAXED) && g_module_on && !g_stopped);
    if (!agent_cards_on() || app_front || sync_engine_online(&g_engine)) return;
    if (g_cards_read_at && now - g_cards_read_at < CARDS_EVERY_MS) return;
    static char doc[SYNC_SCRATCH_SIZE];
    phase("the cards on the screen");
    g_cards_reading = true;
    own_state(doc, sizeof(doc));
    g_cards_reading = false;
}

static void publish_status(void)
{
    mutexLock(&g_lock);
    g_shared.status.link = *sync_engine_status(&g_engine);
    g_shared.status.pending = (uint32_t)sync_engine_pending(&g_engine);
    g_shared.status.configured = g_conf.enabled && !sync_conf_problem(&g_conf);
    g_shared.status.read_only = !may_write();
    g_shared.status.uptime_ms = bl_now_ms();
    const SyncStatus st = g_shared.status.link;
    const uint32_t pending = g_shared.status.pending;
    mutexUnlock(&g_lock);
    {
        static unsigned seen_state = ~0u;
        if ((unsigned)st.state != seen_state) {
            ALOG(BL_LOG_INFO, "link", "state %u -> %u%s%.80s", seen_state == ~0u ? 0u : seen_state, (unsigned)st.state,
                 st.error[0] ? ": " : "", st.error);
            seen_state = (unsigned)st.state;
        }
    }
    if (BL_LOG_ON(g_log_level, BL_LOG_DEBUG)) {
        // What changed since the last turn, not each turn.
        static uint32_t seen[8];
        const uint32_t now_[8] = { (uint32_t)st.state, st.connects, st.publishes, st.orders, st.rejected, st.dropped, pending, st.protocol };
        if (memcmp(seen, now_, sizeof(seen))) {
            memcpy(seen, now_, sizeof(seen));
            ALOG(BL_LOG_DEBUG, "link", "state %u, mqtt %u, connects %u, published %u, orders %u, rejected %u, dropped %u, pending %u%s%.60s",
                 (unsigned)st.state, (unsigned)st.protocol, (unsigned)st.connects, (unsigned)st.publishes, (unsigned)st.orders,
                 (unsigned)st.rejected, (unsigned)st.dropped, (unsigned)pending, st.error[0] ? ", error: " : "", st.error);
        }
    }
}

// ---- the icon of the game played ----

static u64 g_icon_looked;   // the game whose icon was looked for last (0: none)

static size_t read_icon(void *ctx, void *buf, size_t cap)
{
    return fread(buf, 1, cap, (FILE *)ctx);
}

// The app in the foreground (a game, or a homebrew with its own id) has no icon on the broker yet (PlayGuard publishes them,
// docs/sync-protocol.md: one it has not sent, its link offline then, or
// publish_icons turned on since): its JPEG from PlayGuard's icon cache on the
// SD card, streamed a piece at a time (the engine's scratch: no buffer of its
// own), then added to agent_icons.txt, which PlayGuard takes into its
// icons.txt. A game PlayGuard never read (installed or first played since it
// last ran) is not in the cache: without ns the agent cannot read its
// control data, PlayGuard publishes it next time. Looked for once per game.
static void publish_playing_icon(void)
{
    const u64 id = g_playing;
    if (!id || id == g_icon_looked || !g_conf.publish_icons || !sync_engine_online(&g_engine)) return;
    if (sync_titles_kind(&g_titles, id) == SyncTitle_System) return;   // the console's own programs have none
    g_icon_looked = id;
    ALOG(BL_LOG_DEBUG, "icon", "looking for the icon of %016llX", (unsigned long long)id);
    char target[SYNC_ICONS_TARGET_LEN + 1];
    sync_icons_target(g_conf.host, g_conf.port, g_engine.base, target);
    size_t n = read_file(ICONS, g_text, sizeof(g_text));
    if (sync_icons_listed(g_text, n, target, id)) {
        ALOG(BL_LOG_VERBOSE, "icon", "already on the broker (icons.txt)");
        return;
    }
    n = read_file(AGENT_ICONS, g_text, sizeof(g_text));
    if (sync_icons_listed(g_text, n, target, id)) {
        ALOG(BL_LOG_VERBOSE, "icon", "already on the broker (agent_icons.txt)");
        return;
    }
    char path[96], sub[32], id_text[17];
    snprintf(id_text, sizeof(id_text), "%016llX", (unsigned long long)id);
    snprintf(path, sizeof(path), ICON_CACHE "/%s.jpg", id_text);
    snprintf(sub, sizeof(sub), "icon/%s", id_text);
    // Opened first, then measured on the open file (the file cannot change between the two).
    FILE *f = fopen(path, "rb");
    if (!f) {   // PlayGuard's to send
        ALOG(BL_LOG_DEBUG, "icon", "%s: not in PlayGuard's cache (errno %d): PlayGuard will send it", id_text, errno);
        return;
    }
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size < 4 || st.st_size > PLAYSTATS_ICON_MAX) {
        ALOG(BL_LOG_DEBUG, "icon", "%s: cached file out of bounds: PlayGuard will send it", id_text);
        fclose(f);
        return;
    }
    unsigned char head[2];
    const bool jpeg = fread(head, 1, 2, f) == 2 && head[0] == 0xFF && head[1] == 0xD8 && fseek(f, 0, SEEK_SET) == 0;
    const int rc = jpeg ? sync_engine_publish_stream(&g_engine, sub, (size_t)st.st_size, true, read_icon, f) : -1;
    fclose(f);
    if (rc < 0) {
        ALOG(BL_LOG_DEBUG, "icon", "%s: %s", id_text, jpeg ? "the connection was lost on the way" : "not a JPEG");
        // The connection lost on the way: again once it is back.
        if (jpeg && !sync_engine_online(&g_engine)) g_icon_looked = 0;
        return;
    }
    n = read_file(AGENT_ICONS, g_text, sizeof(g_text));
    n = sync_icons_add(g_text, n, sizeof(g_text), target, id, (uint32_t)st.st_size);
    if (n) write_file(AGENT_ICONS, g_text, n);
    ALOG(BL_LOG_INFO, "icon", "%s published from PlayGuard's cache (%u B)", id_text, (unsigned)st.st_size);
}

#ifndef __SWITCH2__
int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return agent_run();
}
#endif

// PlayGuard's folder: the agent loads nothing of it and writes nothing in it
// until PlayGuard has moved it (agent_home.h), then loads it all, once. Asked
// again every turn of the loop while it waits; false until then.
#define HOME_SAY_MS (30 * 1000ULL)
static bool home_check(void)
{
    static const char *told;
    static uint64_t said_at;
    if (g_home_ready) return true;
    if (!s_sd_mounted) return false;
    const char *pending = agent_home_pending("sdmc:/");
    if (pending) {
        if (pending != told) {
            told = pending;
            said_at = bl_now_ms();
            ALOG(BL_LOG_WARN, "home", "%s/%s is still to be moved by PlayGuard: the link and the local rules wait until PlayGuard is opened",
                 AGENT_HOME_EARLIER, pending);
        } else if (bl_now_ms() - said_at >= HOME_SAY_MS) {
            said_at = bl_now_ms();
            ALOG(BL_LOG_VERBOSE, "home", "still waiting for %s/%s", AGENT_HOME_EARLIER, pending);
        }
        return false;
    }
    g_home_ready = true;
    ALOG(told ? BL_LOG_INFO : BL_LOG_DEBUG, "home", "%s: %s", AGENT_HOME_DIR, told ? "moved, taken up" : "in place");
    make_dirs();
    load_conf();
    load_records();
    seen_load();
    ask_load();
    if (told) module_refresh();
    return true;
}

int agent_run(void)
{
    mutexInit(&g_lock);
    mutexInit(&g_access_lock);
    bl_logbuf_init(&g_log_buf, g_log_store, sizeof(g_log_store));
    bl_trace_set(trace_sink);
    agent_shared_init(&g_shared, AGENT_VERSION);
    {
        // What an app asks before it seals link.conf's password (AgentCmd_SealedLink).
        AgentOutboxEnv env;
        uint8_t key[16];
        g_shared.sealed_link = link_key(&env, key);
        memset(key, 0, sizeof(key));
    }
    agent_relay_init(&g_relay);
    agent_relay_set_version(&g_relay, AGENT_VERSION);
    g_relay.host = &g_relay_host;
#ifndef __SWITCH2__
    g_relay.backups = true;
#endif
    {
        char fw[16];
        sysinfo_version_string(hosversionGet(), fw, sizeof(fw));
        snprintf(g_firmware, sizeof(g_firmware), "%s", fw);
    }
    system_paths();
    wait_for_sd(40);
    make_dirs();
    {
        // The journal's level before the first line: agent.conf.
        static BlAgentConf jconf;
        static char jtext[1024];
        const size_t jn = read_file(AGENT_CONF_PATH, jtext, sizeof(jtext));
        bl_agent_conf_parse(&jconf, jn ? jtext : "", jn);
        log_conf_apply(&jconf);
    }
    relay_access_load();
    g_module_on = module_read();
    home_check();
    agent_ipc_start();
    wall_read(bl_now_ms());
    bl_awake_init(&g_awake);
    console_info_awake(&g_awake);
    readings_start();
    if (R_SUCCEEDED(threadCreate(&g_watchdog, watchdog, NULL, NULL, 0x2000, 0x2D, -2))) threadStart(&g_watchdog);
    // Below the loop's priority (0x2C): a check waiting on the network never delays a turn.
    if (R_SUCCEEDED(threadCreate(&g_checks, checks_thread, NULL, NULL, 0x6000, 0x30, -2))) threadStart(&g_checks);
    // The lowest of the agent's threads: a mark never delays the loop, the reads or a check.
    if (R_SUCCEEDED(threadCreate(&g_pulse_thread, pulse_thread, NULL, NULL, 0x4000, 0x31, -2))) threadStart(&g_pulse_thread);
    else ALOG(BL_LOG_ERROR, "pulse", "the life marks' thread did not start: no agent-pulse.log");
    ALOG(BL_LOG_INFO, "agent", "%s started, firmware %s, %s", AGENT_VERSION, g_firmware, g_emummc ? "emuMMC" : "sysMMC");
    ALOG(BL_LOG_DEBUG, "agent", "build %s, module %s, sd %s, conf %s, heap %u KB", AGENT_BUILD[0] ? AGENT_BUILD : "unknown",
         g_module_on ? "on" : "off", s_sd_mounted ? "mounted" : "missing", g_conf_ok ? "read" : "defaults", (unsigned)(INNER_HEAP_SIZE / 1024));
    int seen_off = -1;   // why the link is off, said once
    uint64_t turns = 0, turns_since = bl_now_ms(), slowest = 0, last_turn = turns_since;

    while (!agent_exit_requested()) {
        const uint64_t now = bl_now_ms();
        g_turn_ms = now;
        turns++;
        if (now - last_turn > slowest) slowest = now - last_turn;
        last_turn = now;
        if (now - turns_since >= 30000) {
            const struct mallinfo lmi = mallinfo();
            ALOG(BL_LOG_VERBOSE, "loop", "%u turn(s) in %u s, longest gap %u ms, heap used %d of %d B, phase %s", (unsigned)turns,
                 (unsigned)((now - turns_since) / 1000), (unsigned)slowest, (int)lmi.uordblks, INNER_HEAP_SIZE, g_phase);
            turns = 0;
            slowest = 0;
            turns_since = now;
        }
        phase("the clock (time)");
        wall_read(now);
        if (s_sd_mounted) {
            phase("the journal (SD card)");
            log_flush(now);
        }
        if (!g_home_ready) {
            phase("PlayGuard's folder (SD card)");
            if (!s_sd_mounted && wait_for_sd(1)) make_dirs();
            if (!home_check()) {
                relay_pump();   // the homebrews are told that the link is off
                publish_status();
                mutexLock(&g_lock);
                g_shared.want_reload = false;   // all of it is read once the folder is there
                mutexUnlock(&g_lock);
                phase("waiting (PlayGuard's folder)");
                svcSleepThread(1000000000ULL);
                continue;
            }
        }
        phase("the loop");
        if (now - g_conf_checked >= CONF_CHECK_MS) {
            g_conf_checked = now;
            phase("sync.conf (SD card)");
            reload(false);
        }
        mutexLock(&g_lock);
        // A manager asked it to leave (bl:link's Shutdown), for an update or a stop.
        const bool shutdown = agent_relay_leaving(&g_relay, now);
        const bool front = agent_app_in_front(&g_shared);
        mutexUnlock(&g_lock);
        outbox_look(now);
        if (shutdown && !g_stopped) {
            engine_stop();   // "offline", DISCONNECT
            g_stopped = true;
            ALOG(BL_LOG_INFO, "agent", "stopped: asked to leave the broker");
        } else if (!shutdown && g_stopped) {
            // The update or the stop did not happen: said by the manager, or it is gone.
            g_stopped = false;
            ALOG(BL_LOG_INFO, "agent", "resumed: back on the broker");
        }
        if (g_stopped || !g_conf_ok || !g_conf.enabled || sync_conf_problem(&g_conf)) {
            const int off_why = g_stopped ? 1 : !g_conf_ok ? 2 : !g_conf.enabled ? 3 : 4;
            if (off_why != seen_off) {
                seen_off = off_why;
                ALOG(BL_LOG_INFO, "link", "off: %s", g_stopped ? "asked to leave" : !g_conf_ok ? "no readable settings" :
                     !g_conf.enabled ? "turned off in the settings" : sync_conf_problem(&g_conf));
            }
            phase(PHASE_LINK);
            if (!g_stopped) engine_stop();
            g_link_up = false;
            // PlayGuard's sessions, the new day and the local rules need no
            // broker: with none set, they still run.
            if (g_module_on && !g_stopped) {
                phase("the new day");
                new_day(now, front);
                phase(PHASE_HANDOVER);
                hand_over();
            }
            relay_pump();   // the homebrews are told that the link is off
            rules_tick(now, front);
            cards_tick(now, front);
            group_tick(now, front);   // the list is read without a broker too
            ga_tick(now, false);      // what waited is put away without one too
            time_tick(now, front);
            ask_tick();
            publish_status();
            phase("waiting (link off)");
            svcSleepThread(1000000000ULL);
            // A reload asked while PlayGuard's module is off (hand_over takes the others).
            mutexLock(&g_lock);
            if (g_shared.want_reload) {
                g_shared.want_reload = false;
                mutexUnlock(&g_lock);
                reload(true);
            } else {
                mutexUnlock(&g_lock);
            }
            continue;
        }
        seen_off = -1;
        phase("the network's start (bsd)");
        if (!sockets_up()) {
            svcSleepThread(5000000000ULL);
            continue;
        }
        if (!g_engine_on) engine_start();
        if (g_module_on) {
            phase("the new day");
            new_day(now, front);
            phase(PHASE_HANDOVER);
            hand_over();
        }
        relay_pump();
        rules_tick(now, front);
        cards_tick(now, front);
        phase("the linked consoles");
        group_tick(now, front);
        ga_tick(now, sync_engine_online(&g_engine));
        time_tick(now, front);
        ask_tick();
        phase(PHASE_LINK);
        const int sleep_ms = sync_engine_step(&g_engine, 500);
        g_link_up = sync_engine_online(&g_engine);
        orders_done_save();
        ask_save();
        phase(PHASE_ICON);
        if (g_module_on) publish_playing_icon();
        publish_status();
        phase("waiting");
        if (sleep_ms > 0) svcSleepThread((u64)(sleep_ms > 1000 ? 1000 : sleep_ms) * 1000000ULL);
    }
    // Asked to exit (kaiHEN's Stop): offline, and the journal on the card.
    agent_cards_set(false);
    engine_stop();
    relay_journal();
    relay_access_save();
    orders_done_save();
    ALOG(BL_LOG_INFO, "agent", "stopped: asked to exit");
    if (s_sd_mounted) log_flush(bl_now_ms() + LOG_FLUSH_MS);
    return 0;
}
