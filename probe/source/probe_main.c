// The console probe: a homebrew that asks the console what PlayGuard needs and
// writes the answers, as text, to the SD card (workbench#1048, plan
// plans/playguard/etude-switch2-2026-12-18.md, lot K3). Read only: it opens
// and closes sessions and calls the read commands PlayGuard already makes;
// no setter, no PIN, no NAND write. Built twice from this file: for the
// Switch (libnx; also the control run on a Switch 1) and for the Switch 2
// (libounce, __SWITCH2__), see probe/README.md.
//
// The two HOME-button trials T20 and T21 drive the LED and block HOME for a few
// seconds, then undo it. T22 and T23 (probe_ldn.c) take the console off its Wi-Fi
// to measure a direct link with a second console, then give it back. Nothing else
// is more than a read.
//
// Every line is written to the SD as it is made, so a freeze or a reboot
// leaves the log up to the call that did it: the last "begin" has no "end".
//
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <switch.h>
#ifdef __SWITCH2__
#include <kaihen.h>
#endif

#include "core/nacp.h"
#include "core/pctl_ops.h"
#include "probe_gfx.h"
#include "probe_ldn.h"
#include "probe_menu.h"
#include "probe_text.h"
#include "probe_view.h"

#ifndef PROBE_VERSION
#define PROBE_VERSION "0.0.0"
#endif

#ifdef __SWITCH2__
#define PROBE_FLAVOR "switch2"
#else
#define PROBE_FLAVOR "switch1"
#endif

// The screen is a linear RGBA framebuffer drawn by probe_view (the display set-up
// follows Civ-Autoloader's Switch 2 updater, which runs on libounce; see
// probe/THIRD_PARTY_NOTICES.md). It has not been run by this probe on either
// console yet, so the first start leaves a mark (ui.state) and a start that
// froze before drawing a frame makes the next one run without the screen
// (probe_ui_wanted). The SD log and the report are the result either way.
#ifdef __SWITCH2__
#define PROBE_SCREEN_PROVEN false
#else
#define PROBE_SCREEN_PROVEN false
#endif

#define LOG_DIR      "/config/boreale/probe"
#define LOG_PATH     LOG_DIR "/probe-" PROBE_FLAVOR ".log"
#define LOG_PREVIOUS LOG_DIR "/probe-" PROBE_FLAVOR ".previous.log"
#define REPORT_PATH  LOG_DIR "/probe-" PROBE_FLAVOR ".report.txt"
#define CONF_PATH    LOG_DIR "/probe.conf"
#define STATE_PATH   LOG_DIR "/ui.state"
#define RUN_PATH     LOG_DIR "/probe.run"
#define REPORT_STAMPED LOG_DIR "/probe-" PROBE_FLAVOR "-%s.report.txt"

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
static ProbeRun s_run;
static ProbeConf s_conf;

// The screen and the pad: s_screen is true while the text console is up.
static bool     s_screen;
static bool     s_have_pad;
static PadState s_pad;
static u64      s_last_draw_ms;
static bool     s_in_run;
static bool     s_skip;      // B pressed: the trial that waits for a person ends early
static bool     s_closing;   // the system asked the program to close

static u64 now_ms(void)
{
    return armTicksToNs(armGetSystemTick() - s_t0) / 1000000ULL;
}

// ---- the display ----

typedef struct {
    Framebuffer fb;
    u32         width, height;
} Display;

typedef enum { Scene_Menu, Scene_Confirm, Scene_Run, Scene_Done, Scene_Text } Scene;

static Display s_display;
static Font    s_font;
static struct {
    Scene       scene;
    ProbeMask   mask;
    size_t      cursor;
    const char *notice;
    const char *text;    // Scene_Text: the last report, or the about page
    const char *title;   // its title in the header
    size_t      first;   // its first visible line
    size_t      lines;
} s_view;

static bool try_display(u32 width, u32 height)
{
    NWindow *window = nwindowGetDefault();
    if (R_FAILED(nwindowSetDimensions(window, width, height))) return false;
    memset(&s_display.fb, 0, sizeof(s_display.fb));
    // Two images: with one, the next framebufferBegin waits for a release that never comes.
    if (R_FAILED(framebufferCreate(&s_display.fb, window, width, height, PIXEL_FORMAT_RGBA_8888, 2))) return false;
    if (R_FAILED(framebufferMakeLinear(&s_display.fb))) {
        framebufferClose(&s_display.fb);
        return false;
    }
    s_display.width  = width;
    s_display.height = height;
    return true;
}

static bool start_display(void)
{
    s32 w = 0, h = 0;
    u32 width = 1920, height = 1080;
    if (R_SUCCEEDED(appletGetDefaultDisplayResolution(&w, &h)) && w > 0 && h > 0) {
        width  = (u32)w;
        height = (u32)h;
    }
    if (width > 2560 || height > 1440) {   // a 4K output: 1080p, scaled by the compositor
        width  = 1920;
        height = 1080;
    }
    if (try_display(width, height)) return true;
    if ((width != 1920 || height != 1080) && try_display(1920, 1080)) return true;
    return (width != 1280 || height != 720) ? try_display(1280, 720) : false;
}

static bool start_font(void)
{
    if (R_FAILED(plInitialize(PlServiceType_User))) return false;
    memset(&s_font, 0, sizeof(s_font));
    PlFontData data;
    memset(&data, 0, sizeof(data));
    if (R_SUCCEEDED(plGetSharedFontByType(&data, PlSharedFontType_Standard)) && data.address && data.size)
        font_add_face(&s_font, data.address, data.size);
    if (!s_font.face_count) {
        plExit();
        return false;
    }
    return true;
}

static ProbeRunState s_state;   // see state_save()

static void present(bool finished)
{
    if (!s_screen) return;
    u32 stride = 0;
    u32 *pixels = (u32 *)framebufferBegin(&s_display.fb, &stride);
    if (!pixels) return;
    Canvas canvas = {pixels, (int)s_display.width, (int)s_display.height, (int)(stride / sizeof(u32))};
    switch (s_view.scene) {
    case Scene_Text:
        s_view.lines = probe_view_text(&canvas, &s_font, PROBE_FLAVOR, PROBE_VERSION, s_view.title ? s_view.title : "last report", s_view.text, s_view.first);
        break;
    case Scene_Menu:
    case Scene_Confirm:
        probe_view_menu(&canvas, &s_font, PROBE_FLAVOR, PROBE_VERSION, s_view.mask, s_state.crashed, s_view.cursor, s_view.notice);
        if (s_view.scene == Scene_Confirm) probe_view_confirm(&canvas, &s_font, s_view.cursor);
        break;
    default:
        probe_view_run(&canvas, &s_font, PROBE_FLAVOR, PROBE_VERSION, &s_run, finished);
        break;
    }
    framebufferEnd(&s_display.fb);
}

static void draw_run(bool finished)
{
    if (!s_screen) return;
    s_view.scene = finished ? Scene_Done : Scene_Run;
    present(finished);
    s_last_draw_ms = now_ms();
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
    if (s_in_run) {
        probe_run_tail(&s_run, text, len);
        if (now_ms() - s_last_draw_ms >= 120) draw_run(false);   // the screen follows, without taking a frame per line
    }
}

// The SD card, mounted once: the log, the report, the selection and the screen's
// state file live in LOG_DIR.
static void sd_mount(void)
{
    if (R_FAILED(fsOpenSdCardFileSystem(&s_sd.fs))) return;
    s_sd.fs_open = true;
    fsFsCreateDirectory(&s_sd.fs, "/config");
    fsFsCreateDirectory(&s_sd.fs, "/config/boreale");
    fsFsCreateDirectory(&s_sd.fs, LOG_DIR);
}

// A new log for a run: the one before is kept as .previous.
static void sd_log_open(void)
{
    if (!s_sd.fs_open) return;
    s_sd.size = 0;
    fsFsDeleteFile(&s_sd.fs, LOG_PREVIOUS);
    fsFsRenameFile(&s_sd.fs, LOG_PATH, LOG_PREVIOUS);   // the run before, if any
    fsFsDeleteFile(&s_sd.fs, LOG_PATH);
    if (R_FAILED(fsFsCreateFile(&s_sd.fs, LOG_PATH, 0, 0))) return;
    if (R_SUCCEEDED(fsFsOpenFile(&s_sd.fs, LOG_PATH, FsOpenMode_Write, &s_sd.file))) s_sd.file_open = true;
}

static void sd_log_close(void)
{
    if (s_sd.file_open) fsFileClose(&s_sd.file);
    s_sd.file_open = false;
}

static void sd_unmount(void)
{
    sd_log_close();
    if (s_sd.fs_open) fsFsClose(&s_sd.fs);
    s_sd.fs_open = false;
}

// A small text file, whole: the bytes read (the buffer is always a C string).
static size_t sd_read_text(const char *path, char *buf, size_t cap)
{
    buf[0] = '\0';
    if (!s_sd.fs_open || cap < 2) return 0;
    FsFile f;
    if (R_FAILED(fsFsOpenFile(&s_sd.fs, path, FsOpenMode_Read, &f))) return 0;
    u64 got = 0;
    const Result rc = fsFileRead(&f, 0, buf, cap - 1, FsReadOption_None, &got);
    fsFileClose(&f);
    if (R_FAILED(rc)) got = 0;
    buf[got] = '\0';
    return (size_t)got;
}

// A small text file, replaced whole: written beside it first, then renamed over
// it, so a freeze or a power cut leaves the old file or the new one, never none.
static bool sd_write_text(const char *path, const char *text, size_t len)
{
    if (!s_sd.fs_open) return false;
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fsFsDeleteFile(&s_sd.fs, tmp);
    if (R_FAILED(fsFsCreateFile(&s_sd.fs, tmp, (s64)len, 0))) return false;
    FsFile f;
    if (R_FAILED(fsFsOpenFile(&s_sd.fs, tmp, FsOpenMode_Write, &f))) return false;
    const Result rc = fsFileWrite(&f, 0, text, len, FsWriteOption_Flush);
    fsFileClose(&f);
    if (R_FAILED(rc)) {
        fsFsDeleteFile(&s_sd.fs, tmp);
        return false;
    }
    fsFsDeleteFile(&s_sd.fs, path);
    return R_SUCCEEDED(fsFsRenameFile(&s_sd.fs, tmp, path));
}

// Where the run is, kept on the SD before each trial (and each step of one) so a
// start after a freeze or a crash knows which call did not come back
// (probe_menu.h, "a run that did not come back"). A failed write is not an error
// of the trial: the run goes on without the safety net.
static void state_save(void)
{
    if (!s_state.may_write) return;
    char text[640];
    const size_t n = probe_state_format(&s_state, text, sizeof(text));
    if (n) sd_write_text(RUN_PATH, text, n);
}

static void state_step(const char *step)
{
    snprintf(s_state.step, sizeof(s_state.step), "%s", step ? step : "");
    state_save();
}

// The previous run, read at start. Returns the trial it fell in (or
// PROBE_TEST_COUNT), `step` the step.
static size_t state_load(char *step)
{
    char text[640];
    const size_t n = sd_read_text(RUN_PATH, text, sizeof(text));
    probe_state_parse(&s_state, n ? text : NULL, n);
    const size_t fell = probe_state_recover(&s_state, step);
    if (fell < PROBE_TEST_COUNT) state_save();   // the fall is kept until ticked again
    return fell;
}

// What the console was when the run began, as "key=value" lines: for the head of
// the report and the log. Everything here is read, nothing is asked of a service.
static char s_context[480];

static void build_context(void)
{
    char stamp[24];
    probe_report_stamp((long long)time(NULL), stamp, sizeof(stamp));
    const u32 hos = hosversionGet();
    size_t n = (size_t)snprintf(s_context, sizeof(s_context), "utc=%s\nhos=%u.%u.%u mode=%s\n", stamp, (unsigned)HOSVER_MAJOR(hos),
                                (unsigned)HOSVER_MINOR(hos), (unsigned)HOSVER_MICRO(hos),
                                appletGetOperationMode() == AppletOperationMode_Handheld ? "handheld" : "docked");
    if (n >= sizeof(s_context)) n = sizeof(s_context) - 1;
    // kaiHEN's own description of the build, when the card has it (the file's format is
    // not ours: it is shown as it is, on one line).
    char json[200];
    const size_t got = sd_read_text("/kaihen/system.json", json, sizeof(json));
    if (got) {
        for (size_t i = 0; i < got; i++)
            if (json[i] == '\n' || json[i] == '\r' || json[i] == '\t') json[i] = ' ';
        snprintf(s_context + n, sizeof(s_context) - n, "kaihen/system.json=%s\n", json);
    }
}

// The files of the log folder that are stamped reports, beyond the newest PROBE_REPORTS_KEEP.
static void prune_reports(void)
{
    if (!s_sd.fs_open) return;
    FsDir dir;
    if (R_FAILED(fsFsOpenDirectory(&s_sd.fs, LOG_DIR, FsDirOpenMode_ReadFiles, &dir))) return;
    static char names[64][PROBE_REPORT_NAME_MAX];
    size_t count = 0;
    for (;;) {
        static FsDirectoryEntry entries[16];
        s64 got = 0;
        if (R_FAILED(fsDirRead(&dir, &got, 16, entries)) || got <= 0) break;
        for (s64 i = 0; i < got && count < 64; i++)
            if (strlen(entries[i].name) < PROBE_REPORT_NAME_MAX) snprintf(names[count++], PROBE_REPORT_NAME_MAX, "%s", entries[i].name);
    }
    fsDirClose(&dir);
    size_t stale[64];
    const size_t n = probe_report_stale((const char (*)[PROBE_REPORT_NAME_MAX])names, count, PROBE_FLAVOR, PROBE_REPORTS_KEEP, stale);
    for (size_t i = 0; i < n; i++) {
        char path[160];
        snprintf(path, sizeof(path), LOG_DIR "/%s", names[stale[i]]);
        fsFsDeleteFile(&s_sd.fs, path);
    }
}

// The verdict a trial states for the screen and the report ("GO", "BLOCKED").
static void result(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void result(const char *fmt, ...)
{
    char buf[PROBE_RESULT_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    probe_run_result(&s_run, s_run.current, "%s", buf);
}

// B on the pad ends the wait of a trial that waits for a person (T13, T20 to T23).
static bool skip_requested(void)
{
    if (s_have_pad && !s_skip) {
        padUpdate(&s_pad);
        if (padGetButtonsDown(&s_pad) & HidNpadButton_B) s_skip = true;
    }
    return s_skip;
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
        if (R_SUCCEEDED(rc)) {
            probe_log(&s_log, "firmware=%s", fw.display_version);
            // An NRO on the Switch 2 is told 20.0.0 by its loader while set:sys says 23.0.1
            // (seen 2026-12-21), and every service command is gated on that number: the
            // play timer read was skipped as "firmware below 21.0.0". Trust set:sys, like the agent.
            const u32 real = MAKEHOSVERSION(fw.major, fw.minor, fw.micro);
            if (real > (hos & ~BIT(31))) {
                hosversionSet(real | (hos & BIT(31)));
                probe_logl(&s_log, ProbeLevel_Warning, "hos=%u.%u.%u from the loader is below set:sys %u.%u.%u: using set:sys for every gate",
                           (unsigned)HOSVER_MAJOR(hos), (unsigned)HOSVER_MINOR(hos), (unsigned)HOSVER_MICRO(hos),
                           (unsigned)fw.major, (unsigned)fw.minor, (unsigned)fw.micro);
            }
        } else probe_log(&s_log, "firmware rc=%s", RC(rc));
        SetSysProductModel model = (SetSysProductModel)0;
        rc = setsysGetProductModel(&model);
        probe_log(&s_log, "product_model rc=%s value=%d", RC(rc), (int)model);
        setsysExit();
    } else {
        probe_log(&s_log, "set:sys rc=%s", RC(rc));
    }

    // The same lines as the head of the report.
    for (const char *p = s_context; *p;) {
        const char *end = strchr(p, '\n');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        probe_log(&s_log, "context: %.*s", (int)len, p);
        p += len + (end ? 1 : 0);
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
            // What HEN says about LayeredFS and about the last game it saw start. An older HEN
            // does not know these commands: the result code is the answer.
            HenLayeredFsStatus lf;
            memset(&lf, 0, sizeof(lf));
            rc = henGetLayeredFsStatus(&hen, &lf);
            probe_log(&s_log, "kaihen: layeredfs rc=%s phase=%d result=%s aux=0x%llx", RC(rc), (int)lf.phase, RC(lf.result),
                      (unsigned long long)lf.failure_step);
            HenApplicationLaunchStatus ls;
            memset(&ls, 0, sizeof(ls));
            rc = henGetApplicationLaunchStatus(&hen, &ls);
            probe_log(&s_log, "kaihen: launch rc=%s hook=%s resume=%s observed=%u resumed=%u", RC(rc), RC(ls.hook_result),
                      RC(ls.resume_result), (unsigned)ls.observed_count, (unsigned)ls.resumed_count);
            probe_log(&s_log, "kaihen: launch overlay stage=%u result=%s files=%u published=%u route=%u", (unsigned)ls.overlay_stage,
                      RC(ls.overlay_result), (unsigned)ls.overlay_files, (unsigned)ls.overlay_published, (unsigned)ls.overlay_route);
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
        s->tried = false;   // a service skipped this run is not the answer of the one before
        s->rc    = 0;
        if (probe_state_step_crashed(&s_state, "T1", s->name)) {
            // It took the program down last time: not asked again.
            probe_logl(&s_log, ProbeLevel_Warning, "T1 %-9s skipped: it did not come back last run", s->name);
            continue;
        }
        s->tried = true;
        probe_log(&s_log, "T1 trying %s", s->name);
        state_step(s->name);
        Service srv;
        s->rc = smGetService(&srv, s->name);
        if (R_SUCCEEDED(s->rc)) serviceClose(&srv);
        state_step(NULL);
        const char *hint = probe_sm_hint(s->rc);
        probe_log(&s_log, "T1 %-9s rc=%s%s%s", s->name, RC(s->rc), hint ? " " : "", hint ? hint : "");
    }
    ProbeVerdict v;
    probe_verdict(s_services, n, &v);
    probe_log(&s_log, "T1 verdict=%s opened=%u refused=%u pctl=%d pdm=%d ns=%d", probe_verdict_name(v.kind), v.opened,
              v.refused, v.pctl ? 1 : 0, v.pdm ? 1 : 0, v.ns ? 1 : 0);
    result("%s (%u opened, %u refused)", probe_verdict_name(v.kind), v.opened, v.refused);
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
        if (skip_requested()) {
            probe_log(&s_log, "T13 skipped from the pad");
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

// ---- T17 to T19: the plugin trials (study plans/playguard/etude-haken-plugin-2026-12-20.md, §4) ----
//
// A plugin is not an NRO: pluginRunningApplication() and a plugin's own list of
// supervisor calls belong to the plugin runtime, which this program does not
// link. These trials measure what an NRO can reach of the same questions and
// log the raw answers; the plugin lot (K6a) measures the plugin's side.

#define PLUGIN_STATUS_PATH "/kaihen/plugin-status.txt"
#define PLUGINS_DIR        "/kaihen/plugins"
#define STATUS_MAX         4096   // bytes read of plugin-status.txt
#define STATUS_LINES       24     // lines logged
#define PLUGINS_LISTED     24     // names listed, from HEN and from the SD

// T17: which game is running, by every source this program can ask. Run it
// with a game suspended behind it (start the probe from the album, or from a
// game that loads NROs) and again from the Home menu; on a Switch 1 it is the
// control run. kaiHEN's plugin call is the one source left to the plugin lot.
static void t17_running_application(void)
{
    t_begin("T17", "running application: pm:dmnt, pm:info, ro:dmnt, pdm:qry");
    probe_logl(&s_log, ProbeLevel_Debug, "T17 pluginRunningApplication() is a plugin-runtime call: not linked here, measured by the plugin lot (K6a)");

    u64 pid = 0, pm_program = 0;
    Result pm_rc = pmdmntInitialize();
    probe_logl(&s_log, R_SUCCEEDED(pm_rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "T17 pmdmntInitialize rc=%s", RC(pm_rc));
    if (R_SUCCEEDED(pm_rc)) {
        pm_rc = pmdmntGetApplicationProcessId(&pid);
        probe_log(&s_log, "T17 pm:dmnt GetApplicationProcessId rc=%s pid=%llu", RC(pm_rc), (unsigned long long)pid);
        pmdmntExit();
    }
    if (R_SUCCEEDED(pm_rc)) {
        Result rc = pminfoInitialize();
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "T17 pminfoInitialize rc=%s", RC(rc));
        if (R_SUCCEEDED(rc)) {
            rc = pminfoGetProgramId(&pm_program, pid);
            probe_log(&s_log, "T17 pm:info GetProgramId rc=%s program=%016llX class=%02X", RC(rc),
                      (unsigned long long)pm_program, probe_app_id_class(pm_program));
            if (R_FAILED(rc)) pm_rc = rc;
            pminfoExit();
        } else {
            pm_rc = rc;
        }
    }

#ifdef __SWITCH2__
    // The route a plugin takes to the game's memory (libkaihen/PLUGINS.md): RO's
    // ro:dmnt, with the pid pm:dmnt gave. The handle is closed at once.
    if (pid) {
        Service ro;
        Result rc = kaihenOpenProcessMemoryService(&ro);
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "T17 ro:dmnt open rc=%s", RC(rc));
        if (R_SUCCEEDED(rc)) {
            Handle h = INVALID_HANDLE;
            rc = kaihenGetApplicationProcess(&ro, pid, &h);
            probe_log(&s_log, "T17 ro:dmnt GetApplicationProcess rc=%s handle=%d", RC(rc), h != INVALID_HANDLE ? 1 : 0);
            if (h != INVALID_HANDLE) svcCloseHandle(h);
            serviceClose(&ro);
        }
    } else {
        probe_logl(&s_log, ProbeLevel_Debug, "T17 ro:dmnt skipped: pm:dmnt gave no application pid");
    }
#endif

    // The play log's newest applet event with a program id, as the third voice.
    u64 pdm_program = 0;
    Result rc = pdmqryInitialize();
    probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "T17 pdmqryInitialize rc=%s", RC(rc));
    if (R_SUCCEEDED(rc)) {
        s32 total = 0, start = 0, last = 0;
        rc = pdmqryGetAvailablePlayEventRange(&total, &start, &last);
        if (R_SUCCEEDED(rc) && total > 0) {
            const s32 n = total < EVENTS_SHOWN ? total : EVENTS_SHOWN;
            s32 got = 0;
            rc = pdmqryQueryPlayEvent(start + total - n, s_events, n, &got);
            probe_logl(&s_log, ProbeLevel_Debug, "T17 pdm:qry newest %d rc=%s got=%d", (int)n, RC(rc), (int)got);
            for (s32 i = got - 1; R_SUCCEEDED(rc) && i >= 0 && !pdm_program; i--) {
                const PdmPlayEvent *e = &s_events[i];
                if (e->play_event_type != PdmPlayEventType_Applet) continue;
                const u64 id = ((u64)e->event_data.applet.program_id[0] << 32) | e->event_data.applet.program_id[1];
                probe_logl(&s_log, ProbeLevel_Verbose, "T17 pdm:qry [%2d] applet id=%u type=%u program=%016llX", (int)i,
                           (unsigned)e->event_data.applet.applet_id, (unsigned)e->event_data.applet.event_type, (unsigned long long)id);
                pdm_program = id;
            }
        } else {
            probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Info : ProbeLevel_Warning, "T17 pdm:qry range rc=%s total=%d", RC(rc), (int)total);
        }
        pdmqryExit();
    }
    probe_log(&s_log, "T17 pdm:qry newest applet program=%016llX class=%02X", (unsigned long long)pdm_program,
              probe_app_id_class(pdm_program));

    const ProbeAppAgreement a = probe_app_agreement((u32)pm_rc, pm_program, pdm_program, false, 0);
    probe_logl(&s_log, a == ProbeApp_Differ ? ProbeLevel_Warning : ProbeLevel_Info,
               "T17 verdict=%s pm=%016llX pdm=%016llX (kaiHEN's plugin call: not measured here)", probe_app_agreement_name(a),
               (unsigned long long)pm_program, (unsigned long long)pdm_program);
    result("%s", probe_app_agreement_name(a));
    if (a == ProbeApp_OnlyOne || a == ProbeApp_NoneSeen)
        probe_logl(&s_log, ProbeLevel_Debug, "T17 read: run it again with a game suspended behind the probe if no game was open");
    t_end("T17");
}

// T18: the supervisor calls this program can make, one harmless read-only call
// each, beside the list kaiHEN gives nx-ovlloader's process (what a plugin
// inherits, or not: the plugin lot measures its own). A refused call is data,
// not an error.
typedef struct {
    unsigned    svc;
    const char *name;
    bool        kills;   // outside the process's own list the kernel kills it: not called (see t18_syscalls)
} SvcTrial;

static const SvcTrial SVC_TRIALS[] = {
    {0x06, "QueryMemory", false},     {0x0B, "SleepThread(0)", false}, {0x0C, "GetThreadPriority", false}, {0x0E, "GetThreadCoreMask", false},
    {0x10, "GetCurrentProcessorNumber", false}, {0x24, "GetProcessId", false}, {0x25, "GetThreadId", false}, {0x29, "GetInfo", false},
    // A debug call: not in an NRO's list. The kernel does not return an error for a call a process
    // may not make, it ends the process: it killed the probe on the Switch 2 (23.0.1, 2026-12-21).
    {0x65, "GetProcessList(0)", true},
};

static Result svc_trial(unsigned svc)
{
    u64 v = 0;
    s32 n = 0;
    switch (svc) {
    case 0x06: {
        MemoryInfo mi;
        u32 page = 0;
        return svcQueryMemory(&mi, &page, (u64)(uintptr_t)&mi);
    }
    case 0x0B: svcSleepThread(0); return 0;
    case 0x0C: return svcGetThreadPriority(&n, CUR_THREAD_HANDLE);
    case 0x0E: {
        s32 core = 0;
        u64 aff = 0;
        return svcGetThreadCoreMask(&core, &aff, CUR_THREAD_HANDLE);
    }
    case 0x10: (void)svcGetCurrentProcessorNumber(); return 0;
    case 0x24: return svcGetProcessId(&v, CUR_PROCESS_HANDLE);
    case 0x25: return svcGetThreadId(&v, CUR_THREAD_HANDLE);
    case 0x29: return svcGetInfo(&v, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    case 0x65: return svcGetProcessList(&n, NULL, 0);
    default: return 0xFFFFFFFFu;
    }
}

static void t18_syscalls(void)
{
    t_begin("T18", "supervisor calls: this program's, beside kaiHEN's overlay list");
    probe_logl(&s_log, ProbeLevel_Debug, "T18 list given to nx-ovlloader's process (kaihen-tools): 0x01-0x29 0x34-0x35 0x40-0x45 0x51-0x52");
    probe_logl(&s_log, ProbeLevel_Debug, "T18 this is an NRO's view: a plugin's own list is measured by the plugin lot");
    unsigned ok = 0, refused = 0, beyond = 0, skipped = 0;
    for (size_t i = 0; i < sizeof(SVC_TRIALS) / sizeof(SVC_TRIALS[0]); i++) {
        const SvcTrial *t = &SVC_TRIALS[i];
        const bool listed = probe_svc_in_overlay_list(t->svc);
        if (t->kills) {
            skipped++;
            probe_logl(&s_log, ProbeLevel_Info, "T18 0x%02X %-26s not called: a call a process may not make ends the process (it did on the Switch 2)", t->svc, t->name);
            continue;
        }
        probe_logl(&s_log, ProbeLevel_Verbose, "T18 trying 0x%02X %s", t->svc, t->name);
        const Result rc = svc_trial(t->svc);
        if (R_SUCCEEDED(rc)) ok++; else refused++;
        if (R_SUCCEEDED(rc) && !listed) beyond++;
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Info : ProbeLevel_Warning, "T18 0x%02X %-26s rc=%s overlay_list=%s", t->svc,
                   t->name, RC(rc), listed ? "yes" : "no");
    }
    probe_log(&s_log, "T18 summary tried=%u ok=%u refused=%u skipped=%u ok_beyond_overlay_list=%u",
              ok + refused, ok, refused, skipped, beyond);
    t_end("T18");
}

// T19: /kaihen/plugin-status.txt, the file HEN writes once every plugin has
// been tried: one line per plugin (running, not listed, not started, with the
// stage and result of a failure). To see a failure, put a truncated .nso in
// /kaihen/plugins/<name>/<name>.nso (an empty file renamed) before a restart,
// then run this. The plugins HEN publishes and the folders on the SD are listed
// beside it, to see what the file leaves out.
static char s_status[STATUS_MAX + 1];

static void t19_plugin_status(void)
{
    t_begin("T19", "plugin-status.txt, HEN's plugin list, the plugins folder");
    const char *kind = entry_kind(PLUGIN_STATUS_PATH);
    probe_log(&s_log, "T19 %s: %s", PLUGIN_STATUS_PATH, kind);
    if (strcmp(kind, "file") == 0) {
        FsFile f;
        Result rc = fsFsOpenFile(&s_sd.fs, PLUGIN_STATUS_PATH, FsOpenMode_Read, &f);
        if (R_FAILED(rc)) {
            probe_logl(&s_log, ProbeLevel_Error, "T19 open rc=%s", RC(rc));
        } else {
            s64 size = 0;
            u64 got = 0;
            fsFileGetSize(&f, &size);
            rc = fsFileRead(&f, 0, s_status, STATUS_MAX, FsReadOption_None, &got);
            fsFileClose(&f);
            probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Error, "T19 read rc=%s size=%lld got=%llu", RC(rc),
                       (long long)size, (unsigned long long)got);
            if (R_SUCCEEDED(rc)) {
                s_status[got] = '\0';
                if (size > STATUS_MAX) probe_logl(&s_log, ProbeLevel_Warning, "T19 file is over %d bytes: the end is not read", STATUS_MAX);
                unsigned lines = 0, running = 0, not_listed = 0, not_started = 0, other = 0;
                for (char *p = s_status; *p;) {
                    char *eol = strchr(p, '\n');
                    if (eol) *eol = '\0';
                    size_t n = strlen(p);
                    if (n && p[n - 1] == '\r') p[n - 1] = '\0';
                    if (p[0]) {
                        const ProbeStatusKind k = probe_status_kind(p);
                        lines++;
                        if (k == ProbeStatus_Running) running++;
                        else if (k == ProbeStatus_NotListed) not_listed++;
                        else if (k == ProbeStatus_NotStarted) not_started++;
                        else other++;
                        if (lines <= STATUS_LINES)
                            probe_logl(&s_log, k == ProbeStatus_Running ? ProbeLevel_Verbose : ProbeLevel_Info, "T19 line [%s] %.200s",
                                       probe_status_kind_name(k), p);
                    }
                    if (!eol) break;
                    p = eol + 1;
                }
                probe_log(&s_log, "T19 status lines=%u running=%u not_listed=%u not_started=%u other=%u", lines, running,
                          not_listed, not_started, other);
            }
        }
    } else {
        probe_logl(&s_log, ProbeLevel_Info, "T19 no status file: kaiHEN absent, or it has not started its plugins");
    }

#ifdef __SWITCH2__
    Service ro;
    Result rc = kaihenGetRoSession(&ro);
    if (R_SUCCEEDED(rc)) {
        Service hen;
        rc = kaihenOpenHomebrewSession(&ro, &hen);
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "T19 HEN homebrew session rc=%s", RC(rc));
        if (R_SUCCEEDED(rc)) {
            u32 count = 0;
            rc = henGetPluginCount(&hen, &count);
            probe_log(&s_log, "T19 HEN published plugins rc=%s count=%u", RC(rc), (unsigned)count);
            for (u32 i = 0; R_SUCCEEDED(rc) && i < count && i < PLUGINS_LISTED; i++) {
                HenPluginName name;
                memset(&name, 0, sizeof(name));
                rc = henGetPluginName(&hen, i, &name);
                name.name[sizeof(name.name) - 1] = '\0';
                probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Verbose : ProbeLevel_Warning, "T19 HEN published [%u] rc=%s \"%s\"", (unsigned)i,
                           RC(rc), name.name);
            }
            serviceClose(&hen);
        }
    } else {
        probe_logl(&s_log, ProbeLevel_Warning, "T19 no HEN session (ldr:ro override rc=%s)", RC(rc));
    }
#endif

    // The folders on the SD, names only.
    if (s_sd.fs_open) {
        FsDir dir;
        Result rc = fsFsOpenDirectory(&s_sd.fs, PLUGINS_DIR, FsDirOpenMode_ReadDirs | FsDirOpenMode_ReadFiles, &dir);
        if (R_FAILED(rc)) {
            probe_logl(&s_log, ProbeLevel_Info, "T19 %s rc=%s", PLUGINS_DIR, RC(rc));
        } else {
            static FsDirectoryEntry entries[PLUGINS_LISTED + 1];
            s64 read = 0;
            rc = fsDirRead(&dir, &read, PLUGINS_LISTED + 1, entries);
            probe_log(&s_log, "T19 %s rc=%s entries=%d", PLUGINS_DIR, RC(rc), (int)read);
            for (s64 i = 0; R_SUCCEEDED(rc) && i < read && i < PLUGINS_LISTED; i++) {
                probe_logl(&s_log, ProbeLevel_Verbose, "T19 sd [%2d] %s \"%s\"", (int)i,
                           entries[i].type == FsDirEntryType_Dir ? "dir " : "file", entries[i].name);
            }
            if (read > PLUGINS_LISTED) probe_logl(&s_log, ProbeLevel_Debug, "T19 list cut at %d entries", PLUGINS_LISTED);
            fsDirClose(&dir);
        }
    }
    t_end("T19");
}

// ---- T20, T21: the HOME-button LED and the HOME-button block (lot OQ4 of plans/boreale/etude-oqb-updater-2026-12-20.md) ----
//
// The probe cannot see the LED or press HOME: it sets, waits and logs, and the
// person at the console says what happened (README, workbench#1048). Nothing
// here is persistent: every pattern is finite or carries a timeout, an "off"
// pattern is sent at the end whatever happened, and every block of HOME is
// ended in the same function that began it.

#define LED_PADS_MAX    8
#define LED_PULSE_CYCLES 2                  // the finite pulse: it must stop by itself
#define LED_PULSE_WAIT_MS 6000
#define LED_TIMEOUT_NS  (4ULL * 1000000000ULL)   // the endless pulse: the timeout must stop it
#define LED_TIMEOUT_WAIT_MS 8000
#define HOME_WINDOW_SECONDS 10                // each T21 window

// Waits `ms`, keeping the applet loop alive; false when the system asked the
// program to close.
static bool wait_ms(unsigned ms)
{
    const u64 until = now_ms() + ms;
    while (now_ms() < until) {
        if (!appletMainLoop()) return false;
        if (skip_requested()) return true;   // B: on to the next step, which still ends what this one began
        svcSleepThread(100ULL * 1000000ULL);
    }
    return true;
}

static void led_to_nx(const ProbeLedPattern *in, HidsysNotificationLedPattern *out)
{
    memset(out, 0, sizeof(*out));
    out->baseMiniCycleDuration = in->base_duration;
    out->totalMiniCycles       = in->mini_cycles ? (u8)(in->mini_cycles - 1) : 0;
    out->totalFullCycles       = in->full_cycles;
    out->startIntensity        = in->start_intensity;
    for (unsigned i = 0; i < 16; i++) {
        out->miniCycles[i].ledIntensity     = in->intensity[i];
        out->miniCycles[i].transitionSteps  = in->steps[i];
        out->miniCycles[i].finalStepDuration = in->hold[i];
    }
}

static void led_off_all(const HidsysUniquePadId *pads, s32 count)
{
    ProbeLedPattern off;
    probe_led_off(&off);
    HidsysNotificationLedPattern nx;
    led_to_nx(&off, &nx);
    for (s32 i = 0; i < count; i++) {
        const Result rc = hidsysSetNotificationLedPattern(&nx, pads[i]);
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Verbose : ProbeLevel_Warning, "T20 off pad[%d] rc=%s", (int)i, RC(rc));
    }
}

// T20: a pattern on the HOME button of each controller hidsys lists: first a
// finite pulse (it must stop on its own), then an endless one with a timeout (the
// timeout must stop it), then off. Watch the controllers: the log says when each
// should start and stop, and the verdict is what the person sees.
static HidsysUniquePadId s_pads[LED_PADS_MAX];

static void t20_led(void)
{
    t_begin("T20", "HOME-button LED (hidsys)");
    probe_log(&s_log, "T20 applet_type=%d hos=%u.%u.%u (LED needs 7.0.0+, the timeout form 9.0.0+)", (int)appletGetAppletType(),
              (unsigned)HOSVER_MAJOR(hosversionGet()), (unsigned)HOSVER_MINOR(hosversionGet()), (unsigned)HOSVER_MICRO(hosversionGet()));
    Result rc = hidsysInitialize();
    probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Error, "T20 hidsysInitialize rc=%s", RC(rc));
    if (R_FAILED(rc)) {
        probe_log(&s_log, "T20 verdict=REFUSED (no hidsys session: the LED cannot be driven from this program)");
        t_end("T20");
        return;
    }

    s32 count = 0;
    rc = hidsysGetUniquePadIds(s_pads, LED_PADS_MAX, &count);
    probe_log(&s_log, "T20 hidsysGetUniquePadIds rc=%s count=%d", RC(rc), (int)count);
    if (R_FAILED(rc) || count <= 0) {
        probe_logl(&s_log, ProbeLevel_Warning, "T20 no controller to light: pair a Joy-Con or a Pro Controller and run again");
        hidsysExit();
        t_end("T20");
        return;
    }
    if (count > LED_PADS_MAX) count = LED_PADS_MAX;
    for (s32 i = 0; i < count; i++) {
        HidsysUniquePadType type = (HidsysUniquePadType)0;
        HidNpadInterfaceType iface = (HidNpadInterfaceType)0;
        const Result rt = hidsysGetUniquePadType(s_pads[i], &type);
        const Result ri = hidsysGetUniquePadInterface(s_pads[i], &iface);
        probe_log(&s_log, "T20 pad[%d] type rc=%s value=%d interface rc=%s value=%d", (int)i, RC(rt), (int)type, RC(ri), (int)iface);
    }

    ProbeLedPattern pulse, endless;
    probe_led_pulse(&pulse, LED_PULSE_CYCLES);
    probe_led_pulse(&endless, 0);
    if (!probe_led_pattern_ok(&pulse) || !probe_led_pattern_finite(&pulse) || !probe_led_pattern_ok(&endless)) {
        probe_logl(&s_log, ProbeLevel_Error, "T20 internal: the pattern is not valid, nothing sent");
        hidsysExit();
        t_end("T20");
        return;
    }
    HidsysNotificationLedPattern nx_pulse, nx_endless;
    led_to_nx(&pulse, &nx_pulse);
    led_to_nx(&endless, &nx_endless);

    // (a) the finite pulse, on every pad at once.
    unsigned a_ok = 0;
    probe_log(&s_log, "T20 (a) finite pulse, %d full cycles, base=%u: expect a fade up and down, then dark by itself within %d s",
              LED_PULSE_CYCLES, (unsigned)pulse.base_duration, LED_PULSE_WAIT_MS / 1000);
    for (s32 i = 0; i < count; i++) {
        probe_logl(&s_log, ProbeLevel_Verbose, "T20 (a) setting pad[%d]", (int)i);
        rc = hidsysSetNotificationLedPattern(&nx_pulse, s_pads[i]);
        if (R_SUCCEEDED(rc)) a_ok++;
        probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Info : ProbeLevel_Warning, "T20 (a) pad[%d] rc=%s", (int)i, RC(rc));
    }
    bool alive = wait_ms(LED_PULSE_WAIT_MS);
    probe_log(&s_log, "T20 (a) done accepted=%u/%d: was the light off again by now? (the person notes it)", a_ok, (int)count);

    // (b) the endless pulse with a timeout.
    unsigned b_ok = 0;
    if (alive) {
        probe_log(&s_log, "T20 (b) endless pulse with a %d s timeout: expect it to run, then stop by itself near %d s",
                  (int)(LED_TIMEOUT_NS / 1000000000ULL), (int)(LED_TIMEOUT_NS / 1000000000ULL));
        for (s32 i = 0; i < count; i++) {
            probe_logl(&s_log, ProbeLevel_Verbose, "T20 (b) setting pad[%d]", (int)i);
            rc = hidsysSetNotificationLedPatternWithTimeout(&nx_endless, s_pads[i], LED_TIMEOUT_NS);
            if (R_SUCCEEDED(rc)) b_ok++;
            probe_logl(&s_log, R_SUCCEEDED(rc) ? ProbeLevel_Info : ProbeLevel_Warning, "T20 (b) pad[%d] rc=%s", (int)i, RC(rc));
        }
        alive = wait_ms(LED_TIMEOUT_WAIT_MS);
        probe_log(&s_log, "T20 (b) done accepted=%u/%d: did it stop by itself near the timeout? (the person notes it)", b_ok, (int)count);
    }

    // Whatever happened: dark.
    led_off_all(s_pads, count);
    probe_log(&s_log, "T20 summary pads=%d finite_ok=%u timeout_ok=%u off_sent=1 exit_requested=%d", (int)count, a_ok, b_ok, alive ? 0 : 1);
    result("%d pad(s), calls ok %u/%u: say what you saw", (int)count, a_ok, b_ok);
    hidsysExit();
    t_end("T20");
}

// One window of T21: HOME_WINDOW_SECONDS during which the person presses HOME
// (a short press, then a long one) while the loop counts focus changes. A press
// that goes through takes the focus away from the program.
static unsigned home_window(const char *tag, bool *exit_requested)
{
    unsigned changes = 0;
    int focus = (int)appletGetFocusState();
    const u64 until = now_ms() + (u64)HOME_WINDOW_SECONDS * 1000ULL;
    probe_log(&s_log, "T21 %s window %d s: press HOME now (a short press, then a long one)", tag, HOME_WINDOW_SECONDS);
    while (now_ms() < until) {
        if (!appletMainLoop()) {
            *exit_requested = true;
            probe_logl(&s_log, ProbeLevel_Warning, "T21 %s: the system asked the program to close", tag);
            break;
        }
        if (skip_requested()) {
            probe_log(&s_log, "T21 %s: skipped from the pad", tag);
            break;
        }
        const int f = (int)appletGetFocusState();
        if (f != focus) {
            changes++;
            probe_log(&s_log, "T21 %s focus %d -> %d (change %u)", tag, focus, f, changes);
            focus = f;
        }
        svcSleepThread(100ULL * 1000000ULL);
    }
    probe_log(&s_log, "T21 %s window over focus_changes=%u", tag, changes);
    return changes;
}

// T21: does appletBeginBlockingHomeButton make HOME ignored? A window with the
// block, one with the short-and-long form, and a control window without any, to
// show that a press does move the focus here.
static void t21_home_block(void)
{
    t_begin("T21", "HOME-button block (applet)");
    probe_log(&s_log, "T21 applet_type=%d focus=%d (the block belongs to the application functions: a refusal is an answer)",
              (int)appletGetAppletType(), (int)appletGetFocusState());
    bool exit_requested = false;

    probe_logl(&s_log, ProbeLevel_Debug, "T21 appletBeginBlockingHomeButton(0)");
    const Result rc_a = appletBeginBlockingHomeButton(0);
    probe_logl(&s_log, R_SUCCEEDED(rc_a) ? ProbeLevel_Info : ProbeLevel_Warning, "T21 appletBeginBlockingHomeButton rc=%s", RC(rc_a));
    unsigned changes_a = 0;
    if (R_SUCCEEDED(rc_a)) {
        changes_a = home_window("block", &exit_requested);
        const Result re = appletEndBlockingHomeButton();   // always paired with the begin above
        probe_logl(&s_log, R_SUCCEEDED(re) ? ProbeLevel_Debug : ProbeLevel_Warning, "T21 appletEndBlockingHomeButton rc=%s", RC(re));
    }

    unsigned changes_b = 0;
    Result rc_b = 0;
    if (!exit_requested) {
        probe_logl(&s_log, ProbeLevel_Debug, "T21 appletBeginBlockingHomeButtonShortAndLongPressed(0)");
        rc_b = appletBeginBlockingHomeButtonShortAndLongPressed(0);
        probe_logl(&s_log, R_SUCCEEDED(rc_b) ? ProbeLevel_Info : ProbeLevel_Warning, "T21 appletBeginBlockingHomeButtonShortAndLongPressed rc=%s",
                   RC(rc_b));
        if (R_SUCCEEDED(rc_b)) {
            changes_b = home_window("block-short-long", &exit_requested);
            const Result re = appletEndBlockingHomeButtonShortAndLongPressed();
            probe_logl(&s_log, R_SUCCEEDED(re) ? ProbeLevel_Debug : ProbeLevel_Warning, "T21 appletEndBlockingHomeButtonShortAndLongPressed rc=%s",
                       RC(re));
        }
    }

    unsigned changes_c = 0;
    if (!exit_requested) changes_c = home_window("control", &exit_requested);

    const ProbeHomeVerdict va = probe_home_verdict((u32)rc_a, changes_a, changes_c);
    const ProbeHomeVerdict vb = probe_home_verdict((u32)rc_b, changes_b, changes_c);
    result("block=%s short-long=%s", probe_home_verdict_name(va), probe_home_verdict_name(vb));
    probe_logl(&s_log, va == ProbeHome_NotBlocked ? ProbeLevel_Warning : ProbeLevel_Info,
               "T21 verdict block=%s block-short-long=%s control_changes=%u (UNKNOWN: no press seen in the control window)",
               probe_home_verdict_name(va), probe_home_verdict_name(vb), changes_c);
    t_end("T21");
}

// ---- T22, T23: the direct link between two consoles (probe_ldn.c; study plans/playshelf/etude-liaison-directe-2026-12-22) ----

static bool link_alive(void)
{
    if (!appletMainLoop()) s_closing = true;   // said once: kept
    return !s_closing && !skip_requested();
}

static bool link_closing(void)
{
    if (!appletMainLoop()) s_closing = true;
    return s_closing;
}

static void direct_link(ProbeLdnRole role, const char *id, const char *what)
{
    t_begin(id, what);
    const ProbeLdnHost host = {&s_log, now_ms, link_alive, link_closing};
    char verdict[PROBE_RESULT_MAX] = "";
    probe_ldn_run(role, &host, verdict, sizeof(verdict));
    result("%s", verdict);
    t_end(id);
}

static void t22_link_open(void)
{
    direct_link(ProbeLdnRole_Open, "T22", "direct link (ldn), opening side");
}

static void t23_link_join(void)
{
    direct_link(ProbeLdnRole_Join, "T23", "direct link (ldn), joining side");
}

// ---- the screen: the list, the confirmation, the run ----

typedef void (*TestFn)(void);

// The order of PROBE_TESTS (probe_menu.c).
static const TestFn TEST_FNS[] = {
    t0_context, t1_services, t2_pctl_reads, t4_play_timer, t3_play_log, t14_applications, t12_resources,
    t17_running_application, t18_syscalls, t19_plugin_status, t20_led, t21_home_block, t22_link_open, t23_link_join,
    t13_applet,
};

static void run_selected(ProbeMask mask)
{
    sd_log_open();
    probe_log_init(&s_log, sd_write, &s_sd, now_ms);
    s_t0 = armGetSystemTick();   // the log's clock starts with the run, not with the screen
    probe_run_init(&s_run, mask);
    build_context();
    s_in_run = true;
    probe_log(&s_log, "Boreale probe %s (%s). Send this file and the report back.", PROBE_VERSION, PROBE_FLAVOR);
    probe_log(&s_log, "selected %u trials, ui=%s", probe_mask_count(mask), s_screen ? "screen" : "headless");
    if (!s_sd.file_open) probe_logl(&s_log, ProbeLevel_Warning, "the SD log could not be opened (%s)", LOG_PATH);
    draw_run(false);

    // Ticking a trial that fell last time is trying it again.
    probe_state_forgive(&s_state, mask);
    s_state.active   = true;
    s_state.selected = mask;
    s_state.done     = 0;
    s_state.current  = PROBE_TEST_COUNT;
    s_state.step[0]  = '\0';
    state_save();

    const size_t n = sizeof(TEST_FNS) / sizeof(TEST_FNS[0]);
    if (n != PROBE_TEST_COUNT) probe_logl(&s_log, ProbeLevel_Error, "internal: %u functions for %u trials", (unsigned)n, (unsigned)PROBE_TEST_COUNT);
    for (size_t i = 0; i < n && i < PROBE_TEST_COUNT && !s_closing; i++) {
        if (!probe_mask_has(mask, i)) continue;
        s_skip = false;
        probe_run_begin(&s_run, i, &s_log);
        draw_run(false);
        s_state.current = i;
        s_state.step[0] = '\0';
        state_save();   // before the first call of the trial: a fall is blamed on it
        const u64 t = now_ms();
        TEST_FNS[i]();
        probe_run_end(&s_run, i, &s_log, s_skip, (uint32_t)(now_ms() - t));
        s_state.done |= (ProbeMask)1u << i;
        s_state.current = PROBE_TEST_COUNT;
        s_state.step[0] = '\0';
        state_save();
        if (!appletMainLoop()) s_closing = true;
    }

    probe_log(&s_log, "done lines=%u cut=%u errors=%u warnings=%u", s_log.lines, s_log.cut, s_log.by_level[ProbeLevel_Error],
              s_log.by_level[ProbeLevel_Warning]);
    static char report[6144];
    static char svc[3000];
    svc[0] = '\0';
    if (s_run.status[probe_test_index("T1")] != ProbeRun_Off)
        probe_services_table(svc, sizeof(svc), s_services, PROBE_SERVICE_COUNT < 64 ? PROBE_SERVICE_COUNT : 64);
    const size_t rn = probe_report(report, sizeof(report), PROBE_FLAVOR, PROBE_VERSION, s_context, svc, &s_run, s_log.lines);
    if (!sd_write_text(REPORT_PATH, report, rn)) probe_logl(&s_log, ProbeLevel_Warning, "the report could not be written (%s)", REPORT_PATH);
    {   // a copy that keeps its place when the next run takes the newest one's
        char stamp[24], path[160];
        probe_report_stamp((long long)time(NULL), stamp, sizeof(stamp));
        snprintf(path, sizeof(path), REPORT_STAMPED, stamp);
        if (sd_write_text(path, report, rn)) prune_reports();
    }
    s_state.active  = false;
    s_state.current = PROBE_TEST_COUNT;
    state_save();   // a clean end: the next start has nothing to recover
    s_in_run = false;
    sd_log_close();
    draw_run(true);
}

typedef enum { PKey_None, PKey_Up, PKey_Down, PKey_A, PKey_B, PKey_X, PKey_Y, PKey_L, PKey_R, PKey_Plus } PKey;

// Waits for a press; PKey_B when the system asks the program to close.
static PKey wait_key(void)
{
    for (;;) {
        if (!appletMainLoop()) {
            s_closing = true;
            return PKey_B;
        }
        padUpdate(&s_pad);
        const u64 d = padGetButtonsDown(&s_pad);
        if (d & (HidNpadButton_Up | HidNpadButton_StickLUp)) return PKey_Up;
        if (d & (HidNpadButton_Down | HidNpadButton_StickLDown)) return PKey_Down;
        if (d & HidNpadButton_A) return PKey_A;
        if (d & (HidNpadButton_B | HidNpadButton_Minus)) return PKey_B;
        if (d & HidNpadButton_X) return PKey_X;
        if (d & HidNpadButton_Y) return PKey_Y;
        if (d & HidNpadButton_L) return PKey_L;
        if (d & HidNpadButton_R) return PKey_R;
        if (d & HidNpadButton_Plus) return PKey_Plus;
        svcSleepThread(16ULL * 1000000ULL);
    }
}

// Scrolls the text in s_view until the person leaves it.
static void view_scroll(void)
{
    for (;;) {
        present(false);
        const PKey k = wait_key();
        if (k == PKey_Up && s_view.first) s_view.first--;
        else if (k == PKey_Down && s_view.first + PROBE_VIEW_TEXT_ROWS < s_view.lines) s_view.first++;
        else if (k == PKey_B || k == PKey_A || s_closing) break;
    }
    s_view.scene = Scene_Menu;
    s_view.text  = NULL;
    s_view.title = NULL;
}

// The newest report, and where the last run stopped, read on the console.
static void view_report(void)
{
    static char text[6144 + 640];
    size_t n = sd_read_text(REPORT_PATH, text, 6144);
    char run[640];
    const size_t rn = probe_state_format(&s_state, run, sizeof(run));
    if (rn && n + rn + 32 < sizeof(text)) {
        n += (size_t)snprintf(text + n, sizeof(text) - n, "\n\nprobe.run (where the last run stood):\n%s", run);
    }
    s_view.text  = text;
    s_view.title = "last report";
    s_view.first = 0;
    s_view.scene = Scene_Text;
    view_scroll();
}

// The standard facts of a homebrew: name, version, author, licence, source, credits.
static void view_about(void)
{
    static char text[2048];
    probe_about_text(text, sizeof(text), PROBE_FLAVOR, PROBE_VERSION);
    s_view.text  = text;
    s_view.title = "about";
    s_view.first = 0;
    s_view.scene = Scene_Text;
    view_scroll();
}

// The list. Returns the mask to run, or 0 to leave.
static ProbeMask menu(const char *notice, ProbeMask start)
{
    s_view.mask   = start;
    s_view.cursor = 0;
    s_view.notice = notice;
    for (;;) {
        s_view.scene = Scene_Menu;
        present(false);
        switch (wait_key()) {
        case PKey_Up:   s_view.cursor = s_view.cursor ? s_view.cursor - 1 : PROBE_TEST_COUNT - 1; break;
        case PKey_Down: s_view.cursor = s_view.cursor + 1 < PROBE_TEST_COUNT ? s_view.cursor + 1 : 0; break;
        case PKey_X:    s_view.mask = probe_mask_defaults(); break;
        case PKey_Y:    s_view.mask = (s_view.mask & probe_mask_reads()) == probe_mask_reads() ? probe_mask_defaults() : probe_mask_reads(); break;
        case PKey_A:
            if (probe_test_acts(s_view.cursor) && !probe_mask_has(s_view.mask, s_view.cursor)) {
                s_view.scene = Scene_Confirm;   // a trial that acts is ticked only after this
                present(false);
                if (wait_key() == PKey_A) s_view.mask = probe_mask_confirmed(s_view.mask, s_view.cursor);
            } else {
                s_view.mask = probe_mask_toggle(s_view.mask, s_view.cursor);
            }
            break;
        case PKey_L:    view_report(); break;
        case PKey_R:    view_about(); break;
        case PKey_Plus: return s_view.mask;
        case PKey_B:    return 0;
        default:        break;
        }
        if (s_closing) return 0;
    }
}

// The screen's state file: "begin" before the console is touched, "ok" once a
// frame was drawn, "done" after a clean exit.
static void ui_state(const char *word)
{
    sd_write_text(STATE_PATH, word, strlen(word));
}

int main(void)
{
    s_t0 = armGetSystemTick();
    smInitialize();   // libnx's default init closes it again
    sd_mount();
    {
        char text[512];
        const size_t n = sd_read_text(CONF_PATH, text, sizeof(text));
        probe_conf_parse(&s_conf, n ? text : NULL, n);
    }
    // A run that did not come back: blame it, and start from what it had left.
    char fell_step[PROBE_STEP_MAX];
    const size_t fell = state_load(fell_step);
    ProbeMask start = s_conf.mask & ~s_state.crashed;
    static char fell_notice[200];
    const char *notice = NULL;
    if (fell < PROBE_TEST_COUNT) {
        start = probe_mask_unasked(probe_state_resume(&s_state)) ? probe_mask_unasked(probe_state_resume(&s_state)) : start;
        if (fell_step[0])
            snprintf(fell_notice, sizeof(fell_notice), "The last run stopped in %s at %s: skipped now. The rest is ticked.",
                     PROBE_TESTS[fell].id, fell_step);
        else
            snprintf(fell_notice, sizeof(fell_notice), "The last run stopped in %s: unticked. The trials it had not run are ticked.",
                     PROBE_TESTS[fell].id);
        notice = fell_notice;
    }
    char state[16];
    sd_read_text(STATE_PATH, state, sizeof(state));
    const bool want_screen = probe_ui_wanted(s_conf.ui, state[0] ? state : NULL, PROBE_SCREEN_PROVEN);

    if (want_screen) {
        ui_state("begin");
        if (start_font() && start_display()) {
            padConfigureInput(1, HidNpadStyleSet_NpadStandard);
            padInitializeDefault(&s_pad);
            s_screen   = true;
            s_have_pad = true;
            // A first frame proves the display: only then is the mark moved on.
            s_view.scene  = Scene_Menu;
            s_view.mask   = start;
            s_view.notice = notice;
            present(false);
            ui_state("ok");
        } else {
            ui_state("done");   // it failed cleanly: not a freeze, the next start tries again
        }
    }

    if (s_screen) {
        if (!notice && !s_conf.found) notice = "No saved selection yet: the defaults are ticked.";
        for (;;) {
            const ProbeMask mask = menu(notice, start);
            if (!mask || s_closing) break;
            if (s_conf.may_write) {   // the reads only: a trial that acts is never kept
                static char text[512];
                const size_t n = probe_conf_write(&s_conf, mask, text, sizeof(text));
                if (n) sd_write_text(CONF_PATH, text, n);
            }
            run_selected(mask);
            if (s_closing) break;
            notice = "The previous log was kept as probe-" PROBE_FLAVOR ".previous.log.";
            start  = probe_mask_unasked(mask);   // the direct link is confirmed for each run
            if (wait_key() != PKey_A) break;   // A: back to the list; + or B: quit
        }
    } else {
        // No screen: the saved reads, and the trials that act only if the file asks for them.
        run_selected((s_conf.mask | s_conf.acts) & ~s_state.crashed);
    }

    if (s_screen) {
        ui_state("done");
        framebufferClose(&s_display.fb);
        font_close(&s_font);
        plExit();
    }
    sd_unmount();
    smExit();
    return 0;
}
