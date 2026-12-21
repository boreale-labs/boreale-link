// probe_text — the pure half of the console probe (probe/): the log line
// writer, the Result code names and the verdict over the services a session
// could open. No libnx, so the host tests feed it made-up results; the other
// half, probe_main.c, only calls the console and hands the answers here.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where a line goes: the SD log (one write per line, so a freeze keeps what
// came before it) and, on a build with a screen, the console.
typedef void (*ProbeSinkFn)(void *ctx, const char *text, size_t len);
// Milliseconds since the probe started; NULL leaves the lines without a time.
typedef uint64_t (*ProbeClockFn)(void);

#define PROBE_LINE_MAX 320   // longer lines are cut, and counted in `cut`

// The five levels of the log, as in the apps: a line is "[ms] L text" with L
// one of E W I D V. probe_log is Info.
typedef enum {
    ProbeLevel_Error = 0,
    ProbeLevel_Warning,
    ProbeLevel_Info,
    ProbeLevel_Debug,
    ProbeLevel_Verbose,
} ProbeLevel;

typedef struct {
    ProbeSinkFn  sink;
    void        *ctx;
    ProbeClockFn clock;
    unsigned     lines;
    unsigned     cut;
    unsigned     by_level[5];   // lines written at each ProbeLevel, for the run's per-trial status
} ProbeLog;

void probe_log_init(ProbeLog *log, ProbeSinkFn sink, void *ctx, ProbeClockFn clock);

// One line: "[   1234 ms] I text\n" (no time without a clock, the level letter stays).
void probe_log(ProbeLog *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void probe_logl(ProbeLog *log, ProbeLevel level, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
char probe_level_letter(ProbeLevel level);

// A block of text with its own line breaks (pctl_dump's report), each line
// under `tag`.
void probe_log_block(ProbeLog *log, const char *tag, const char *block);

// "0x00000415 (2021-0002)": the Result code and the number the system shows
// (2000 + module, then the description on four digits). 0 reads "0x00000000 ok".
void probe_rc_text(uint32_t rc, char *out, size_t size);

// What a refusal of sm means, as Atmosphère names them (module 21), or NULL
// when the code is not one of them. A hint only: the code is always logged.
const char *probe_sm_hint(uint32_t rc);

// ---- T1: which services a session can be opened on ----

typedef struct {
    const char *name;
    uint32_t    rc;
    bool        tried;
} ProbeService;

// The services PlayGuard reads or the probe watches, in the order the probe
// opens them (the ones a refusal would end the port first).
extern const char *const PROBE_SERVICE_NAMES[];
extern const size_t      PROBE_SERVICE_COUNT;

typedef enum {
    ProbeVerdict_NoGo = 0,   // neither pctl nor pdm opened
    ProbeVerdict_Partial,    // one of the two, or only others
    ProbeVerdict_Go,         // a pctl session and pdm:qry both opened
} ProbeVerdictKind;

typedef struct {
    unsigned tried, opened, refused;
    bool     pctl, pdm, ns;       // any pctl:* / pdm:qry / ns:am2 opened
    ProbeVerdictKind kind;
} ProbeVerdict;

// What each service is for in our programs, as far as the repositories say so:
// "agent" when boreale-link's agent declares it (agent/boreale-link.json), then
// the use. NULL for a service the probe only watches.
const char *probe_service_use(const char *name);

// The about page (R in the list): the standard facts of a homebrew, name, version,
// build, author, licence, source, what it does and what it credits. Returns the length.
size_t probe_about_text(char *out, size_t cap, const char *flavor, const char *version);
// The report's services table, one line per service: name, answer, use.
// Returns the length written.
size_t      probe_services_table(char *out, size_t cap, const ProbeService *services, size_t count);

void        probe_verdict(const ProbeService *services, size_t count, ProbeVerdict *out);
const char *probe_verdict_name(ProbeVerdictKind kind);   // "GO", "PARTIAL", "NO-GO"

// ---- T17 to T19: the plugin trials (workbench#1048, study of 2026-12-20) ----

// The class byte of a program id (0x01 for a Switch 1 title 0100..., 0x04 for
// a Switch 2 title 04...): the first byte, nothing else is assumed of the id.
unsigned probe_app_id_class(uint64_t program_id);

// T17: do the sources of "which game is running" agree? pm:dmnt (rc, program),
// the play log's newest applet event (0 = none) and, on the console, the
// plugin call of kaiHEN (not reachable from an NRO: pass 0 and `have_hen` false).
typedef enum {
    ProbeApp_NoneSeen = 0,   // no source names a game
    ProbeApp_Agree,          // every source that names a game names the same
    ProbeApp_Differ,         // two sources name different programs
    ProbeApp_OnlyOne,        // one source names a game, the others do not
} ProbeAppAgreement;

ProbeAppAgreement probe_app_agreement(uint32_t pm_rc, uint64_t pm_program, uint64_t pdm_program, bool have_hen,
                                      uint64_t hen_program);
const char *probe_app_agreement_name(ProbeAppAgreement a);

// T18: is a supervisor call number on the list kaiHEN gives nx-ovlloader's
// process (0x01-0x29, 0x34-0x35, 0x40-0x45, 0x51-0x52, as kaihen-tools
// documents it)? A plugin's own list is measured by the plugin lot; this is
// the documented one, to set beside what the NRO could call.
bool probe_svc_in_overlay_list(unsigned svc);

// T19: what a line of /kaihen/plugin-status.txt says of its plugin.
typedef enum {
    ProbeStatus_Other = 0,
    ProbeStatus_Running,
    ProbeStatus_NotListed,
    ProbeStatus_NotStarted,
} ProbeStatusKind;

ProbeStatusKind probe_status_kind(const char *line);
const char *probe_status_kind_name(ProbeStatusKind kind);


// ---- T20, T21: the HOME-button LED and the HOME-button block (OQ4, workbench#1190) ----

// A notification-LED pattern in plain fields, so the host can check the bounds
// the console wants before probe_main.c copies it into libnx's struct. Every
// value is a nibble (0..15); `mini_cycles` is the count (1..16, libnx stores it
// minus one); `full_cycles` 0 would repeat for ever, which the probe only ever
// asks for together with a timeout.
typedef struct {
    uint8_t base_duration;    // 0 = off; 1..15 = 12.5 ms .. 187.5 ms per step
    uint8_t mini_cycles;
    uint8_t full_cycles;
    uint8_t start_intensity;
    uint8_t intensity[16];
    uint8_t steps[16];        // fading steps to reach the intensity (0 = instant)
    uint8_t hold[16];         // multiplier of base_duration at the end of the mini cycle
} ProbeLedPattern;

// A soft pulse: up to full brightness and back, `full_cycles` times (1..15;
// 0 is the endless form, for the timeout trial).
void probe_led_pulse(ProbeLedPattern *out, unsigned full_cycles);
// All zero: the LED off.
void probe_led_off(ProbeLedPattern *out);
// Does every field fit the nibble the console reads?
bool probe_led_pattern_ok(const ProbeLedPattern *p);
// Does the pattern stop by itself (a finite number of cycles, or off)?
bool probe_led_pattern_finite(const ProbeLedPattern *p);

// T21: what a window with the HOME button blocked says, set beside a window
// without the block. `focus_changes_*` count the focus changes seen during
// each window: a HOME press that goes through moves the program out of focus.
typedef enum {
    ProbeHome_Refused = 0,   // the call to block failed: no window to judge
    ProbeHome_Unknown,       // no HOME press seen in the control window: nobody pressed
    ProbeHome_Blocked,       // pressed in the control window, ignored in the blocked one
    ProbeHome_NotBlocked,    // the press went through although the call succeeded
} ProbeHomeVerdict;

ProbeHomeVerdict probe_home_verdict(uint32_t block_rc, unsigned focus_changes_blocked, unsigned focus_changes_control);
const char *probe_home_verdict_name(ProbeHomeVerdict v);

#ifdef __cplusplus
}
#endif
