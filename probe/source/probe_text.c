// probe_text — see probe_text.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_text.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void probe_log_init(ProbeLog *log, ProbeSinkFn sink, void *ctx, ProbeClockFn clock)
{
    memset(log, 0, sizeof(*log));
    log->sink  = sink;
    log->ctx   = ctx;
    log->clock = clock;
}

static void emit(ProbeLog *log, const char *text, size_t len, bool cut)
{
    if (cut) log->cut++;
    log->lines++;
    if (log->sink) log->sink(log->ctx, text, len);
}

char probe_level_letter(ProbeLevel level)
{
    switch (level) {
    case ProbeLevel_Error:   return 'E';
    case ProbeLevel_Warning: return 'W';
    case ProbeLevel_Debug:   return 'D';
    case ProbeLevel_Verbose: return 'V';
    default:                 return 'I';
    }
}

// Prefix and level, then the text, cut to the line size with the newline kept.
static void line(ProbeLog *log, ProbeLevel level, const char *fmt, va_list ap)
{
    char buf[PROBE_LINE_MAX];
    int  at = 0;
    if (log->clock) {
        at = snprintf(buf, sizeof(buf), "[%7llu ms] ", (unsigned long long)log->clock());
        if (at < 0) at = 0;
    }
    buf[at++] = probe_level_letter(level);
    buf[at++] = ' ';
    int n = vsnprintf(buf + at, sizeof(buf) - (size_t)at, fmt, ap);
    bool cut = false;
    if (n < 0) n = 0;
    size_t len = (size_t)at + (size_t)n;
    if (len > sizeof(buf) - 2) {
        len = sizeof(buf) - 2;
        cut = true;
    }
    buf[len++] = '\n';
    buf[len]   = '\0';
    if ((unsigned)level < 5) log->by_level[level]++;
    emit(log, buf, len, cut);
}

void probe_log(ProbeLog *log, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    line(log, ProbeLevel_Info, fmt, ap);
    va_end(ap);
}

void probe_logl(ProbeLog *log, ProbeLevel level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    line(log, level, fmt, ap);
    va_end(ap);
}

void probe_log_block(ProbeLog *log, const char *tag, const char *block)
{
    if (!block) return;
    const char *p = block;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t n = eol ? (size_t)(eol - p) : strlen(p);
        if (n > 0 || eol) probe_log(log, "%s%s%.*s", tag ? tag : "", tag ? " " : "", (int)n, p);
        if (!eol) break;
        p = eol + 1;
    }
}

void probe_rc_text(uint32_t rc, char *out, size_t size)
{
    if (!out || !size) return;
    if (rc == 0) {
        snprintf(out, size, "0x00000000 ok");
        return;
    }
    snprintf(out, size, "0x%08X (%04u-%04u)", (unsigned)rc, 2000u + (rc & 0x1FFu), (rc >> 9) & 0x1FFFu);
}

// sm's own results, module 21 (Atmosphère's sm::Result*): 2021-0001 out of
// processes, -0002 not initialized, -0003 out of sessions, -0004 already
// registered, -0006 invalid service name, -0007 not registered, -0008 not
// allowed, -0009 access control too large.
const char *probe_sm_hint(uint32_t rc)
{
    if ((rc & 0x1FFu) != 21u) return NULL;
    switch ((rc >> 9) & 0x1FFFu) {
    case 1: return "out of processes";
    case 2: return "sm not initialized";
    case 3: return "out of sessions";
    case 4: return "already registered";
    case 6: return "invalid service name";
    case 7: return "service not registered";
    case 8: return "not allowed";
    case 9: return "access control too large";
    default: return NULL;
    }
}

// Cheap and inert ones first, then the parental-control and play-log
// services PlayGuard lives on, the system clock and settings, the network,
// the process managers and the rest. Only opened and closed: no command.
const char *const PROBE_SERVICE_NAMES[] = {
    "set:sys", "set",     "psm",    "ts",     "apm",
    "pctl:s",  "pctl:r",  "pctl:a", "pctl",
    "pdm:qry", "pdm:ntfy",
    "ns:am2",  "ns:ec",   "acc:u0", "acc:u1",
    "time:u",  "time:s",  "time:a",
    "nifm:u",  "nifm:s",  "nifm:a", "bsd:u",  "bsd:s",  "ssl",    "sfdnsres", "ldn:u", "ldn:s",
    "spl:",    "pm:info", "pm:dmnt", "caps:a", "avm",    "es",
    "hid",     "hid:sys", "fsp-srv", "lr",     "ldr:ro",
};
const size_t PROBE_SERVICE_COUNT = sizeof(PROBE_SERVICE_NAMES) / sizeof(PROBE_SERVICE_NAMES[0]);

typedef struct {
    const char *name, *use;
} ServiceUse;

// Checked against agent/boreale-link.json (service_access) and the study of
// 2026-12-18 (plans/playguard/etude-switch2-2026-12-18.md, section 5): only what
// they say is written here.
static const ServiceUse SERVICE_USE[] = {
    {"pctl:a", "agent, PlayGuard: parental controls, read and write"},
    {"pctl:s", "agent, PlayGuard: parental controls, read and write"},
    {"pctl:r", "agent: parental controls, read only"},
    {"pdm:qry", "agent, PlayGuard: the play log"},
    {"ns:am2", "PlayGuard: installed games (list, check, delete)"},
    {"set:sys", "agent: system settings"},
    {"set", "agent: system settings"},
    {"psm", "agent"},
    {"ts", "agent"},
    {"apm", "agent"},
    {"omm", "agent"},
    {"spl:", "agent"},
    {"time:u", "agent: the clock"},
    {"time:s", "PlayGuard: sets the system clock (NTP)"},
    {"bsd:u", "agent: network link (MQTT over TLS)"},
    {"bsd:s", "agent: network link (MQTT over TLS)"},
    {"sfdnsres", "agent: network link (DNS)"},
    {"ssl", "agent: network link (TLS)"},
    {"nifm:u", "agent: network link"},
    {"ldn:u", "the direct link between two consoles (T22, T23)"},
    {"fsp-srv", "agent: the SD card and the logs"},
    {"ldr:ro", "kaiHEN: its session (T0)"},
};

const char *probe_service_use(const char *name)
{
    for (size_t i = 0; name && i < sizeof(SERVICE_USE) / sizeof(SERVICE_USE[0]); i++)
        if (strcmp(SERVICE_USE[i].name, name) == 0) return SERVICE_USE[i].use;
    return NULL;
}

size_t probe_services_table(char *out, size_t cap, const ProbeService *services, size_t count)
{
    if (!out || !cap) return 0;
    out[0] = '\0';
    size_t len = 0;
    for (size_t i = 0; services && i < count; i++) {
        const ProbeService *s = &services[i];
        if (!s->name) continue;
        char answer[48];
        if (!s->tried) snprintf(answer, sizeof(answer), "skipped");
        else if (s->rc == 0) snprintf(answer, sizeof(answer), "open");
        else {
            char rc[32];
            probe_rc_text(s->rc, rc, sizeof(rc));
            snprintf(answer, sizeof(answer), "refused %s", rc);
        }
        const char *use = probe_service_use(s->name);
        const int n = snprintf(out + len, cap - len, "%-9s %-34s %s\n", s->name, answer, use ? use : "");
        if (n < 0 || (size_t)n >= cap - len) break;   // a table that does not fit is cut at a line
        len += (size_t)n;
    }
    return len;
}

static bool opened(const ProbeService *s)
{
    return s->tried && s->rc == 0;
}

void probe_verdict(const ProbeService *services, size_t count, ProbeVerdict *out)
{
    memset(out, 0, sizeof(*out));
    for (size_t i = 0; services && i < count; i++) {
        const ProbeService *s = &services[i];
        if (!s->tried) continue;
        out->tried++;
        if (opened(s)) out->opened++; else out->refused++;
        if (!opened(s) || !s->name) continue;
        if (strncmp(s->name, "pctl", 4) == 0) out->pctl = true;
        if (strcmp(s->name, "pdm:qry") == 0) out->pdm = true;
        if (strcmp(s->name, "ns:am2") == 0) out->ns = true;
    }
    if (out->pctl && out->pdm) out->kind = ProbeVerdict_Go;
    else if (out->pctl || out->pdm || out->opened > 0) out->kind = ProbeVerdict_Partial;
    else out->kind = ProbeVerdict_NoGo;
}

const char *probe_verdict_name(ProbeVerdictKind kind)
{
    switch (kind) {
    case ProbeVerdict_Go:      return "GO";
    case ProbeVerdict_Partial: return "PARTIAL";
    default:                   return "NO-GO";
    }
}

// ---- T17 to T19 ----

unsigned probe_app_id_class(uint64_t program_id)
{
    return (unsigned)(program_id >> 56);
}

ProbeAppAgreement probe_app_agreement(uint32_t pm_rc, uint64_t pm_program, uint64_t pdm_program, bool have_hen,
                                      uint64_t hen_program)
{
    uint64_t named[3];
    unsigned n = 0, sources = 2u + (have_hen ? 1u : 0u);
    if (pm_rc == 0 && pm_program) named[n++] = pm_program;
    if (pdm_program) named[n++] = pdm_program;
    if (have_hen && hen_program) named[n++] = hen_program;
    if (n == 0) return ProbeApp_NoneSeen;
    for (unsigned i = 1; i < n; i++)
        if (named[i] != named[0]) return ProbeApp_Differ;
    return n < sources ? ProbeApp_OnlyOne : ProbeApp_Agree;
}

const char *probe_app_agreement_name(ProbeAppAgreement a)
{
    switch (a) {
    case ProbeApp_Agree:   return "AGREE";
    case ProbeApp_Differ:  return "DIFFER";
    case ProbeApp_OnlyOne: return "ONLY-ONE";
    default:               return "NONE";
    }
}

bool probe_svc_in_overlay_list(unsigned svc)
{
    return (svc >= 0x01 && svc <= 0x29) || (svc >= 0x34 && svc <= 0x35) || (svc >= 0x40 && svc <= 0x45) ||
           (svc >= 0x51 && svc <= 0x52);
}

// Case-blind search: the status file's wording is kaiHEN's, "running", "not
// listed", "not started"; "not started" wins over a stage that says "started".
static bool has(const char *line, const char *word)
{
    const size_t n = strlen(word);
    for (const char *p = line; *p; p++) {
        size_t i = 0;
        while (i < n && p[i]) {
            char a = p[i], b = word[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (a != b) break;
            i++;
        }
        if (i == n) return true;
    }
    return false;
}

ProbeStatusKind probe_status_kind(const char *line)
{
    if (!line) return ProbeStatus_Other;
    if (has(line, "not listed")) return ProbeStatus_NotListed;
    if (has(line, "not started")) return ProbeStatus_NotStarted;
    if (has(line, "running")) return ProbeStatus_Running;
    return ProbeStatus_Other;
}

const char *probe_status_kind_name(ProbeStatusKind kind)
{
    switch (kind) {
    case ProbeStatus_Running:    return "running";
    case ProbeStatus_NotListed:  return "not-listed";
    case ProbeStatus_NotStarted: return "not-started";
    default:                     return "other";
    }
}

// ---- T20, T21 ----

void probe_led_off(ProbeLedPattern *out)
{
    if (out) memset(out, 0, sizeof(*out));
}

void probe_led_pulse(ProbeLedPattern *out, unsigned full_cycles)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->base_duration   = 8;   // 100 ms a step
    out->mini_cycles     = 2;
    out->full_cycles     = (uint8_t)(full_cycles > 15 ? 15 : full_cycles);
    out->start_intensity = 0;
    out->intensity[0] = 15;   // fade up
    out->steps[0]     = 4;
    out->hold[0]      = 4;
    out->intensity[1] = 0;    // and down
    out->steps[1]     = 4;
    out->hold[1]      = 4;
}

bool probe_led_pattern_ok(const ProbeLedPattern *p)
{
    if (!p) return false;
    if (p->base_duration > 15 || p->full_cycles > 15 || p->start_intensity > 15) return false;
    if (p->mini_cycles < 1 || p->mini_cycles > 16) return p->base_duration == 0 && p->mini_cycles == 0;   // off: all zero
    for (unsigned i = 0; i < 16; i++)
        if (p->intensity[i] > 15 || p->steps[i] > 15 || p->hold[i] > 15) return false;
    return true;
}

bool probe_led_pattern_finite(const ProbeLedPattern *p)
{
    if (!p) return false;
    return p->base_duration == 0 || p->full_cycles != 0;
}

ProbeHomeVerdict probe_home_verdict(uint32_t block_rc, unsigned focus_changes_blocked, unsigned focus_changes_control)
{
    if (block_rc != 0) return ProbeHome_Refused;
    if (focus_changes_blocked > 0) return ProbeHome_NotBlocked;
    if (focus_changes_control == 0) return ProbeHome_Unknown;
    return ProbeHome_Blocked;
}

const char *probe_home_verdict_name(ProbeHomeVerdict v)
{
    switch (v) {
    case ProbeHome_Blocked:    return "BLOCKED";
    case ProbeHome_NotBlocked: return "NOT-BLOCKED";
    case ProbeHome_Unknown:    return "UNKNOWN";
    default:                   return "REFUSED";
    }
}

size_t probe_about_text(char *out, size_t cap, const char *flavor, const char *version)
{
    if (!out || !cap) return 0;
    const int n = snprintf(out, cap,
        "Boreale probe\n"
        "Version  %s (%s build)\n"
        "Author   JigSawFr\n"
        "Licence  GPLv3-or-later\n"
        "Source   github.com/boreale-labs/boreale-link (probe/)\n"
        "\n"
        "What it does\n"
        "It asks the console what PlayGuard, PlayShelf and the agent need\n"
        "(services, firmware, kaiHEN, parental controls) and writes the answers\n"
        "to the SD card. It only reads, except the trials marked \"acts\",\n"
        "which stay unticked until you confirm them.\n"
        "\n"
        "Files it writes (SD card, /config/boreale/probe/)\n"
        "probe-<build>.log, probe-<build>.report.txt (and dated copies),\n"
        "probe.conf, ui.state, probe.run.\n"
        "\n"
        "Send back\n"
        "The .log and the newest .report.txt, in an issue on the repository.\n"
        "\n"
        "Credits\n"
        "Screen code adapted from Civ-Autoloader by Sean (MIT).\n"
        "stb_truetype by Sean Barrett (public domain / MIT).\n"
        "Built with devkitPro (libnx, libounce).\n",
        version ? version : "?", flavor ? flavor : "?");
    if (n < 0) { out[0] = '\0'; return 0; }
    return (size_t)n >= cap ? cap - 1 : (size_t)n;
}
