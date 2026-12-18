// The console probe: a homebrew that asks the console what PlayGuard needs and
// writes the answers, as text, to the SD card (workbench#1048, plan
// plans/playguard/etude-switch2-2026-12-18.md, lot K3). Read only: it opens
// and closes sessions and calls the read commands PlayGuard already makes;
// no setter, no PIN, no NAND write. Built twice from this file: for the
// Switch (libnx; also the control run on a Switch 1) and for the Switch 2
// (libounce, __SWITCH2__), see probe/README.md.
//
// Every line is written to the SD as it is made, so a freeze or a reboot
// leaves the log up to the call that did it: the last "begin" has no "end".
//
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <switch.h>
#ifdef __SWITCH2__
#include <kaihen.h>
#endif

#include "core/nacp.h"
#include "core/pctl_ops.h"
#include "probe_text.h"

#ifndef PROBE_VERSION
#define PROBE_VERSION "0.0.0"
#endif

#ifdef __SWITCH2__
#define PROBE_FLAVOR "switch2"
#else
#define PROBE_FLAVOR "switch1"
#endif

// The Switch 2 has no console on screen (nothing is known of its framebuffer
// under libounce): the SD log is the report. The Switch 1 run shows it too.
#ifndef __SWITCH2__
#define PROBE_SCREEN 1
#endif

#define LOG_DIR      "/config/boreale/probe"
#define LOG_PATH     LOG_DIR "/probe-" PROBE_FLAVOR ".log"
#define LOG_PREVIOUS LOG_DIR "/probe-" PROBE_FLAVOR ".previous.log"

#define WATCH_SECONDS 45   // T13: how long the app is watched for focus and mode changes
#define EVENTS_SHOWN  24   // T3: the newest play-log entries listed
#define GAMES_SHOWN   12   // T14: installed applications listed

// ---- the SD log ----

typedef struct {
    FsFileSystem fs;
    FsFile       file;
    s64          size;
    bool         fs_open, file_open;
} SdLog;

static SdLog    s_sd;
static ProbeLog s_log;
static u64      s_t0;

static u64 now_ms(void)
{
    return armTicksToNs(armGetSystemTick() - s_t0) / 1000000ULL;
}

static void sd_write(void *ctx, const char *text, size_t len)
{
    SdLog *sd = (SdLog *)ctx;
    if (sd->file_open) {
        const s64 end = sd->size + (s64)len;
        if (R_SUCCEEDED(fsFileSetSize(&sd->file, (u64)end)) &&
            R_SUCCEEDED(fsFileWrite(&sd->file, sd->size, text, len, FsWriteOption_Flush)))
            sd->size = end;
    }
#ifdef PROBE_SCREEN
    fwrite(text, 1, len, stdout);
    consoleUpdate(NULL);
#endif
}

static void sd_open(void)
{
    if (R_FAILED(fsOpenSdCardFileSystem(&s_sd.fs))) return;
    s_sd.fs_open = true;
    fsFsCreateDirectory(&s_sd.fs, "/config");
    fsFsCreateDirectory(&s_sd.fs, "/config/boreale");
    fsFsCreateDirectory(&s_sd.fs, LOG_DIR);
    fsFsDeleteFile(&s_sd.fs, LOG_PREVIOUS);
    fsFsRenameFile(&s_sd.fs, LOG_PATH, LOG_PREVIOUS);   // the run before, if any
    fsFsDeleteFile(&s_sd.fs, LOG_PATH);
    if (R_FAILED(fsFsCreateFile(&s_sd.fs, LOG_PATH, 0, 0))) return;
    if (R_SUCCEEDED(fsFsOpenFile(&s_sd.fs, LOG_PATH, FsOpenMode_Write, &s_sd.file))) s_sd.file_open = true;
}

static void sd_close(void)
{
    if (s_sd.file_open) fsFileClose(&s_sd.file);
    if (s_sd.fs_open) fsFsClose(&s_sd.fs);
    s_sd.file_open = s_sd.fs_open = false;
}

// ---- helpers ----

static const char *rc_str(Result rc, char *buf, size_t size)
{
    probe_rc_text(rc, buf, size);
    return buf;
}

#define RC(rc) rc_str((rc), (char[48]){0}, 48)

static void t_begin(const char *id, const char *what)
{
    probe_log(&s_log, "begin %s %s", id, what);
}

static void t_end(const char *id)
{
    probe_log(&s_log, "end %s", id);
}

static const char *entry_kind(const char *path)
{
    if (!s_sd.fs_open) return "no-sd";
    FsDirEntryType type;
    if (R_FAILED(fsFsGetEntryType(&s_sd.fs, path, &type))) return "absent";
    return type == FsDirEntryType_Dir ? "dir" : "file";
}

// ---- the tests ----

// What this run is, and the signals the kit could tell kaiHEN from Atmosphère by.
static void t0_context(void)
{
    t_begin("T0", "context");
    probe_log(&s_log, "probe=%s flavor=%s", PROBE_VERSION, PROBE_FLAVOR);
#ifdef __SWITCH2__
    probe_log(&s_log, "build: __SWITCH2__ (libounce)");
#else
    probe_log(&s_log, "build: libnx");
#endif
    const u32 hos = hosversionGet();
    probe_log(&s_log, "hos=%u.%u.%u atmosphere=%d", (unsigned)HOSVER_MAJOR(hos), (unsigned)HOSVER_MINOR(hos),
              (unsigned)HOSVER_MICRO(hos), hosversionIsAtmosphere() ? 1 : 0);

    Result rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        SetSysFirmwareVersion fw;
        rc = setsysGetFirmwareVersion(&fw);
        if (R_SUCCEEDED(rc)) probe_log(&s_log, "firmware=%s", fw.display_version);
        else probe_log(&s_log, "firmware rc=%s", RC(rc));
        SetSysProductModel model = (SetSysProductModel)0;
        rc = setsysGetProductModel(&model);
        probe_log(&s_log, "product_model rc=%s value=%d", RC(rc), (int)model);
        setsysExit();
    } else {
        probe_log(&s_log, "set:sys rc=%s", RC(rc));
    }

    probe_log(&s_log, "tick_freq=%llu", (unsigned long long)armGetSystemTickFreq());
    probe_log(&s_log, "sd: /atmosphere=%s /kaihen=%s /kaihen/plugins=%s /switch=%s /bootloader=%s",
              entry_kind("/atmosphere"), entry_kind("/kaihen"), entry_kind("/kaihen/plugins"),
              entry_kind("/switch"), entry_kind("/bootloader"));

    // T11: how the program was started. A Switch 1 NRO run from a Switch 1 title shows
    // here that it has its own loader environment and process.
    probe_log(&s_log, "env: nso=%d has_heap=%d own_process=0x%08X", envIsNso() ? 1 : 0, envHasHeapOverride() ? 1 : 0,
              (unsigned)envGetOwnProcessHandle());
    const char *next = envHasNextLoad() ? "yes" : "no";
    probe_log(&s_log, "env: next_load_path=%s", next);

#ifdef __SWITCH2__
    // kaiHEN's own session, the signal that can replace the folder heuristic of
    // core/sys_platform (workbench#1048).
    Service ro;
    rc = kaihenGetRoSession(&ro);
    probe_log(&s_log, "kaihen: ldr:ro override rc=%s", RC(rc));
    if (R_SUCCEEDED(rc)) {
        Service hen;
        rc = kaihenOpenHomebrewSession(&ro, &hen);
        probe_log(&s_log, "kaihen: homebrew session rc=%s", RC(rc));
        if (R_SUCCEEDED(rc)) {
            HenStatus status;
            memset(&status, 0, sizeof(status));
            rc = henGetStatus(&hen, &status);
            probe_log(&s_log, "kaihen: status rc=%s protocol=%u init_rc=%s", RC(rc), (unsigned)status.protocol_version,
                      RC(status.initialization_result));
            serviceClose(&hen);
        }
    }
#endif
    t_end("T0");
}

// T1: which services a session opens on. Opened and closed, nothing sent.
static ProbeService s_services[64];

static void t1_services(void)
{
    t_begin("T1", "services (open, close)");
    const size_t n = PROBE_SERVICE_COUNT < 64 ? PROBE_SERVICE_COUNT : 64;
    for (size_t i = 0; i < n; i++) {
        ProbeService *s = &s_services[i];
        s->name  = PROBE_SERVICE_NAMES[i];
        s->tried = true;
        probe_log(&s_log, "T1 trying %s", s->name);
        Service srv;
        s->rc = smGetService(&srv, s->name);
        if (R_SUCCEEDED(s->rc)) serviceClose(&srv);
        const char *hint = probe_sm_hint(s->rc);
        probe_log(&s_log, "T1 %-9s rc=%s%s%s", s->name, RC(s->rc), hint ? " " : "", hint ? hint : "");
    }
    ProbeVerdict v;
    probe_verdict(s_services, n, &v);
    probe_log(&s_log, "T1 verdict=%s opened=%u refused=%u pctl=%d pdm=%d ns=%d", probe_verdict_name(v.kind), v.opened,
              v.refused, v.pctl ? 1 : 0, v.pdm ? 1 : 0, v.ns ? 1 : 0);
    t_end("T1");
}

// T2: the parental controls' read commands, raw (pctl_dump), then the status.
static char s_report[24 * 1024];

static void t2_pctl_reads(void)
{
    t_begin("T2", "pctl read commands (pctl_dump)");
    s_report[0] = '\0';
    pctl_dump(s_report, sizeof(s_report));
    probe_log_block(&s_log, "pctl", s_report);
    PctlStatus st;
    memset(&st, 0, sizeof(st));
    pctl_status_fetch(&st);
    probe_log(&s_log, "T2 status session=%s safety_level=%d/%u pin_len=%d/%u restriction=%d/%d temp_unlocked=%d/%d pairing=%d/%d",
              RC(st.session_rc), st.safety_level_ok, (unsigned)st.safety_level, st.pin_length_ok, (unsigned)st.pin_length,
              st.restriction_enabled_ok, st.restriction_enabled, st.temp_unlocked_ok, st.temp_unlocked,
              st.pairing_active_ok, st.pairing_active);
    t_end("T2");
}

// T4: the play timer as the Parental Controls app set it: set a limit there before the run.
static void t4_play_timer(void)
{
    t_begin("T4", "play timer (read)");
    PtState pt;
    memset(&pt, 0, sizeof(pt));
    pctl_play_timer_query(&pt);
    probe_log(&s_log, "T4 session=%d/%s fw_supported=%d valid=%d/%s enabled=%d/%d restricted=%d/%d unlocked=%d/%d",
              pt.session_valid, RC(pt.session_rc), pt.fw_supported, pt.valid, RC(pt.config_rc), pt.enabled_valid, pt.enabled,
              pt.restricted_valid, pt.restricted, pt.temporary_unlocked_valid, pt.temporary_unlocked);
    probe_log(&s_log, "T4 days_min=%u,%u,%u,%u,%u,%u,%u alarm_only=%d", (unsigned)pt.day_min[0], (unsigned)pt.day_min[1],
              (unsigned)pt.day_min[2], (unsigned)pt.day_min[3], (unsigned)pt.day_min[4], (unsigned)pt.day_min[5],
              (unsigned)pt.day_min[6], pt.alarm_only);
    probe_log(&s_log, "T4 remaining_ns=%lld valid=%d/%s", (long long)pt.remaining_ns, pt.remaining_valid, RC(pt.remaining_rc));
    PtSample sample;
    memset(&sample, 0, sizeof(sample));
    pctl_play_timer_sample(&sample);
    probe_log(&s_log, "T4 sample unlocked=%s enabled=%s restricted=%s block=%s remaining_ns=%lld spent_ns=%llu extra_ns=%llu",
              RC(sample.unlocked_rc), RC(sample.enabled_rc), RC(sample.restricted_rc), RC(sample.block_rc),
              (long long)sample.remaining_ns, (unsigned long long)sample.spent_ns, (unsigned long long)sample.extra_ns);
    t_end("T4");
}

// T3: the play log (pdm:qry), as raw as the types allow. Account events are
// counted, never listed.
static PdmPlayEvent s_events[EVENTS_SHOWN];

static void t3_play_log(void)
{
    t_begin("T3", "play log (pdm:qry)");
    Result rc = pdmqryInitialize();
    probe_log(&s_log, "T3 pdmqryInitialize rc=%s", RC(rc));
    if (R_SUCCEEDED(rc)) {
        s32 total = 0, start = 0, last = 0;
        rc = pdmqryGetAvailablePlayEventRange(&total, &start, &last);
        probe_log(&s_log, "T3 range rc=%s total=%d start=%d end=%d", RC(rc), (int)total, (int)start, (int)last);
        if (R_SUCCEEDED(rc) && total > 0) {
            const s32 n = total < EVENTS_SHOWN ? total : EVENTS_SHOWN;
            s32 got = 0;
            rc = pdmqryQueryPlayEvent(start + total - n, s_events, n, &got);
            probe_log(&s_log, "T3 query newest %d rc=%s got=%d", (int)n, RC(rc), (int)got);
            for (s32 i = 0; R_SUCCEEDED(rc) && i < got && i < n; i++) {
                const PdmPlayEvent *e = &s_events[i];
                if (e->play_event_type == PdmPlayEventType_Applet) {
                    probe_log(&s_log, "T3 [%2d] applet id=%u type=%u policy=%u program=%08X%08X user_ts=%llu steady_ts=%llu", (int)i,
                              (unsigned)e->event_data.applet.applet_id, (unsigned)e->event_data.applet.event_type,
                              (unsigned)e->event_data.applet.log_policy, (unsigned)e->event_data.applet.program_id[0],
                              (unsigned)e->event_data.applet.program_id[1], (unsigned long long)e->timestamp_user,
                              (unsigned long long)e->timestamp_steady);
                } else {
                    probe_log(&s_log, "T3 [%2d] event_type=%u user_ts=%llu steady_ts=%llu", (int)i, (unsigned)e->play_event_type,
                              (unsigned long long)e->timestamp_user, (unsigned long long)e->timestamp_steady);
                }
            }
        }
        pdmqryExit();
    }
    t_end("T3");
}

// T14: the installed applications (ns) and their control data, to see what a
// Switch 2 title (a 04... id) shows in the record and the NACP.
static NsApplicationRecord  s_records[GAMES_SHOWN];
static NsApplicationControlData s_control;

static void t14_applications(void)
{
    t_begin("T14", "installed applications (ns:am2) and NACP");
    Result rc = nsInitialize();
    probe_log(&s_log, "T14 nsInitialize rc=%s", RC(rc));
    if (R_SUCCEEDED(rc)) {
        s32 got = 0;
        rc = nsListApplicationRecord(s_records, GAMES_SHOWN, 0, &got);
        probe_log(&s_log, "T14 nsListApplicationRecord rc=%s got=%d", RC(rc), (int)got);
        u32 lang_index = 0;
        nacp_console_language(&lang_index);
        for (s32 i = 0; R_SUCCEEDED(rc) && i < got && i < GAMES_SHOWN; i++) {
            const u64 id = s_records[i].application_id;
            u64 size = 0;
            const bool ok = nacp_read_control(id, &s_control, false, &size);
            char name[0x40] = "";
            if (ok) nacp_name(&s_control.nacp, sizeof(s_control.nacp), lang_index, name, sizeof(name));
            probe_log(&s_log, "T14 [%2d] id=%016llX class=%02X control=%d size=%llu name=\"%s\" version=\"%s\" attr=0x%X lang=0x%X parental=0x%X",
                      (int)i, (unsigned long long)id, (unsigned)(id >> 56), ok ? 1 : 0, (unsigned long long)size, name,
                      ok ? s_control.nacp.display_version : "", ok ? (unsigned)s_control.nacp.attribute_flag : 0u,
                      ok ? (unsigned)s_control.nacp.supported_language_flag : 0u,
                      ok ? (unsigned)s_control.nacp.parental_control_flag : 0u);
        }
        nsExit();
    }
    t_end("T14");
}

// T12: the cores and priorities the program runs with, the memory the system
// gives it, and the biggest block it can allocate. An NRO's, as the baseline of
// a plugin's (which is measured by the plugin lot, not here).
static void t12_resources(void)
{
    t_begin("T12", "cores, priorities, memory");
    u64 v = 0;
    Result rc = svcGetInfo(&v, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    probe_log(&s_log, "T12 core_mask rc=%s value=0x%llX", RC(rc), (unsigned long long)v);
    rc = svcGetInfo(&v, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0);
    probe_log(&s_log, "T12 priority_mask rc=%s value=0x%llX", RC(rc), (unsigned long long)v);
    rc = svcGetInfo(&v, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    probe_log(&s_log, "T12 total_memory rc=%s bytes=%llu", RC(rc), (unsigned long long)v);
    rc = svcGetInfo(&v, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    probe_log(&s_log, "T12 used_memory rc=%s bytes=%llu", RC(rc), (unsigned long long)v);
    s32 prio = 0, core = 0;
    u64 affinity = 0;
    rc = svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    probe_log(&s_log, "T12 thread_priority rc=%s value=%d", RC(rc), (int)prio);
    rc = svcGetThreadCoreMask(&core, &affinity, CUR_THREAD_HANDLE);
    probe_log(&s_log, "T12 thread_core rc=%s core=%d affinity=0x%llX current_core=%d", RC(rc), (int)core,
              (unsigned long long)affinity, (int)svcGetCurrentProcessorNumber());
    size_t largest = 0;
    for (size_t mib = 1; mib <= 256; mib *= 2) {
        void *p = malloc(mib << 20);
        if (!p) break;
        free(p);
        largest = mib;
    }
    probe_log(&s_log, "T12 largest_malloc_mib=%u (power of two, up to 256)", (unsigned)largest);
    t_end("T12");
}

// T13: the applet type, and what changes while the program is open: focus and
// operation mode, polled for WATCH_SECONDS. Press HOME, sleep and wake the
// console, dock or undock it meanwhile; the changes are the answer.
static void t13_applet(void)
{
    t_begin("T13", "applet type, focus and mode");
    probe_log(&s_log, "T13 applet_type=%d focus=%d operation_mode=%d", (int)appletGetAppletType(), (int)appletGetFocusState(),
              (int)appletGetOperationMode());
    int focus = (int)appletGetFocusState();
    int mode  = (int)appletGetOperationMode();
    const u64 until = now_ms() + (u64)WATCH_SECONDS * 1000ULL;
    probe_log(&s_log, "T13 watching for %d s: press HOME, sleep and wake, dock or undock now", WATCH_SECONDS);
    bool exit_requested = false;
    while (now_ms() < until) {
        if (!appletMainLoop()) {
            exit_requested = true;
            break;
        }
        const int f = (int)appletGetFocusState();
        const int m = (int)appletGetOperationMode();
        if (f != focus) probe_log(&s_log, "T13 focus %d -> %d", focus, f);
        if (m != mode) probe_log(&s_log, "T13 operation_mode %d -> %d", mode, m);
        focus = f;
        mode  = m;
        svcSleepThread(250ULL * 1000000ULL);
    }
    probe_log(&s_log, "T13 watch over exit_requested=%d", exit_requested ? 1 : 0);
    t_end("T13");
}

int main(void)
{
    s_t0 = armGetSystemTick();
    smInitialize();   // libnx's default init closes it again
#ifdef PROBE_SCREEN
    consoleInit(NULL);
#endif
    sd_open();
    probe_log_init(&s_log, sd_write, &s_sd, now_ms);
    probe_log(&s_log, "Boreale console probe %s (%s). Read only. Send this file back.", PROBE_VERSION, PROBE_FLAVOR);
    if (!s_sd.file_open) probe_log(&s_log, "warning: the SD log could not be opened (%s)", LOG_PATH);

    // Order: the cheap, inert reads first; the long watch last.
    t0_context();
    t1_services();
    t2_pctl_reads();
    t4_play_timer();
    t3_play_log();
    t14_applications();
    t12_resources();
    t13_applet();

    probe_log(&s_log, "done lines=%u cut=%u", s_log.lines, s_log.cut);
    sd_close();
#ifdef PROBE_SCREEN
    consoleUpdate(NULL);
    printf("\nDone: %s\nPress + to quit.\n", LOG_PATH);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    for (int i = 0; i < 600 && appletMainLoop(); i++) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        svcSleepThread(100ULL * 1000000ULL);
    }
    consoleExit(NULL);
#endif
    smExit();
    return 0;
}
