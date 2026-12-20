// probe_text: the log line writer, the Result names and the verdict of the console probe.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include "probe_text.h"

#include <string.h>

typedef struct {
    char     text[2048];
    size_t   len;
    unsigned writes;
} Mem;

static void mem_sink(void *ctx, const char *s, size_t n)
{
    Mem *m = (Mem *)ctx;
    if (m->len + n < sizeof(m->text)) {
        memcpy(m->text + m->len, s, n);
        m->len += n;
        m->text[m->len] = '\0';
    }
    m->writes++;
}

static uint64_t fake_clock(void) { return 1234; }

static void test_lines(void)
{
    Mem m = {{0}, 0, 0};
    ProbeLog log;
    probe_log_init(&log, mem_sink, &m, fake_clock);
    probe_log(&log, "T1 %s rc=%u", "pctl:s", 7u);
    CHECK(strcmp(m.text, "[   1234 ms] I T1 pctl:s rc=7\n") == 0);
    CHECK(m.writes == 1 && log.lines == 1 && log.cut == 0);

    // No clock: no time, the level stays.
    Mem n = {{0}, 0, 0};
    probe_log_init(&log, mem_sink, &n, NULL);
    probe_log(&log, "plain");
    CHECK(strcmp(n.text, "I plain\n") == 0);

    // A line over the limit is cut, ends with a newline, and is counted.
    Mem c = {{0}, 0, 0};
    probe_log_init(&log, mem_sink, &c, NULL);
    char big[PROBE_LINE_MAX * 2];
    memset(big, 'x', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    probe_log(&log, "%s", big);
    CHECK(c.len == PROBE_LINE_MAX - 1);
    CHECK(c.text[c.len - 1] == '\n');
    CHECK(log.cut == 1 && log.lines == 1);

    // Without a sink nothing is written, and nothing crashes.
    probe_log_init(&log, NULL, NULL, NULL);
    probe_log(&log, "nowhere");
    CHECK(log.lines == 1);
}

static void test_levels(void)
{
    Mem m = {{0}, 0, 0};
    ProbeLog log;
    probe_log_init(&log, mem_sink, &m, NULL);
    probe_logl(&log, ProbeLevel_Error, "e");
    probe_logl(&log, ProbeLevel_Warning, "w");
    probe_logl(&log, ProbeLevel_Info, "i");
    probe_logl(&log, ProbeLevel_Debug, "d");
    probe_logl(&log, ProbeLevel_Verbose, "v");
    CHECK(strcmp(m.text, "E e\nW w\nI i\nD d\nV v\n") == 0);
    CHECK(log.lines == 5);
    CHECK(probe_level_letter((ProbeLevel)99) == 'I');
}

static void test_block(void)
{
    Mem m = {{0}, 0, 0};
    ProbeLog log;
    probe_log_init(&log, mem_sink, &m, NULL);
    probe_log_block(&log, "pctl", "1006 a\n1031 b\n\nlast");
    CHECK(strcmp(m.text, "I pctl 1006 a\nI pctl 1031 b\nI pctl \nI pctl last\n") == 0);
    CHECK(log.lines == 4);
    probe_log_block(&log, NULL, NULL);
    CHECK(log.lines == 4);
}

static void test_rc(void)
{
    char s[48];
    probe_rc_text(0, s, sizeof(s));
    CHECK(strcmp(s, "0x00000000 ok") == 0);
    probe_rc_text(0xE15, s, sizeof(s));                  // module 21, description 7
    CHECK(strcmp(s, "0x00000E15 (2021-0007)") == 0);
    probe_rc_text(0x1015, s, sizeof(s));
    CHECK(strcmp(s, "0x00001015 (2021-0008)") == 0);
    char tiny[6];
    probe_rc_text(0xE15, tiny, sizeof(tiny));            // truncated, still terminated
    CHECK(strlen(tiny) == 5);
    probe_rc_text(1, NULL, 0);                           // no crash

    CHECK(probe_sm_hint(0xE15) && strcmp(probe_sm_hint(0xE15), "service not registered") == 0);
    CHECK(probe_sm_hint(0x1015) && strcmp(probe_sm_hint(0x1015), "not allowed") == 0);
    CHECK(probe_sm_hint(0x415) && strcmp(probe_sm_hint(0x415), "sm not initialized") == 0);
    CHECK(probe_sm_hint(0x202) == NULL);                 // module 2 is not sm
    CHECK(probe_sm_hint(0x1415) == NULL);                // description 10: unknown
    CHECK(probe_sm_hint(0) == NULL);
}

static void test_services(void)
{
    // The table: no empty, over-long (sm names are 8 bytes) or repeated name.
    CHECK(PROBE_SERVICE_COUNT > 20);
    for (size_t i = 0; i < PROBE_SERVICE_COUNT; i++) {
        const char *n = PROBE_SERVICE_NAMES[i];
        CHECK(n && n[0] && strlen(n) <= 8);
        for (size_t j = i + 1; j < PROBE_SERVICE_COUNT; j++) CHECK(strcmp(n, PROBE_SERVICE_NAMES[j]) != 0);
    }
    // What the verdict looks for is in the table.
    bool pctl = false, pdm = false, ns = false;
    for (size_t i = 0; i < PROBE_SERVICE_COUNT; i++) {
        pctl = pctl || strncmp(PROBE_SERVICE_NAMES[i], "pctl", 4) == 0;
        pdm  = pdm || strcmp(PROBE_SERVICE_NAMES[i], "pdm:qry") == 0;
        ns   = ns || strcmp(PROBE_SERVICE_NAMES[i], "ns:am2") == 0;
    }
    CHECK(pctl && pdm && ns);
}

static void test_verdict(void)
{
    ProbeVerdict v;
    ProbeService all_open[] = { {"pctl:s", 0, true}, {"pdm:qry", 0, true}, {"ns:am2", 0, true}, {"psm", 0xE15, true} };
    probe_verdict(all_open, 4, &v);
    CHECK(v.kind == ProbeVerdict_Go && v.pctl && v.pdm && v.ns);
    CHECK(v.tried == 4 && v.opened == 3 && v.refused == 1);
    CHECK(strcmp(probe_verdict_name(v.kind), "GO") == 0);

    ProbeService only_pctl[] = { {"pctl:a", 0, true}, {"pdm:qry", 0x1015, true} };
    probe_verdict(only_pctl, 2, &v);
    CHECK(v.kind == ProbeVerdict_Partial && v.pctl && !v.pdm);
    CHECK(strcmp(probe_verdict_name(v.kind), "PARTIAL") == 0);

    // Only inert services open: still a partial answer, not a go.
    ProbeService only_set[] = { {"set:sys", 0, true}, {"pctl:s", 0x1015, true}, {"pdm:qry", 0x1015, true} };
    probe_verdict(only_set, 3, &v);
    CHECK(v.kind == ProbeVerdict_Partial && v.opened == 1);

    ProbeService none[] = { {"pctl:s", 0x1015, true}, {"pdm:qry", 0xE15, true} };
    probe_verdict(none, 2, &v);
    CHECK(v.kind == ProbeVerdict_NoGo && v.opened == 0 && v.refused == 2);
    CHECK(strcmp(probe_verdict_name(v.kind), "NO-GO") == 0);

    // A service not tried does not count either way (the probe stopped early).
    ProbeService skipped[] = { {"pctl:s", 0, false}, {"pdm:qry", 0, false} };
    probe_verdict(skipped, 2, &v);
    CHECK(v.kind == ProbeVerdict_NoGo && v.tried == 0);

    probe_verdict(NULL, 0, &v);
    CHECK(v.kind == ProbeVerdict_NoGo);
}

static void test_app_agreement(void)
{
    const uint64_t sw1 = 0x0100000000001000ULL, sw2 = 0x0400000000001000ULL;
    CHECK(probe_app_id_class(sw1) == 0x01 && probe_app_id_class(sw2) == 0x04 && probe_app_id_class(0) == 0);
    CHECK(probe_app_agreement(0, sw2, sw2, false, 0) == ProbeApp_Agree);
    CHECK(probe_app_agreement(0, sw2, sw2, true, sw2) == ProbeApp_Agree);
    CHECK(probe_app_agreement(0, sw1, sw2, false, 0) == ProbeApp_Differ);
    CHECK(probe_app_agreement(0, sw2, sw2, true, sw1) == ProbeApp_Differ);
    // pm:dmnt refused (the Switch 2 case of the precedent): only the others speak.
    CHECK(probe_app_agreement(0x1015, 0, sw2, false, 0) == ProbeApp_OnlyOne);
    CHECK(probe_app_agreement(0x1015, sw2, sw2, false, 0) == ProbeApp_OnlyOne);   // rc wins over a stale program
    CHECK(probe_app_agreement(0, sw2, 0, true, sw2) == ProbeApp_OnlyOne);
    CHECK(probe_app_agreement(0x1015, 0, 0, false, 0) == ProbeApp_NoneSeen);
    CHECK(strcmp(probe_app_agreement_name(ProbeApp_Agree), "AGREE") == 0);
    CHECK(strcmp(probe_app_agreement_name(ProbeApp_Differ), "DIFFER") == 0);
    CHECK(strcmp(probe_app_agreement_name(ProbeApp_OnlyOne), "ONLY-ONE") == 0);
    CHECK(strcmp(probe_app_agreement_name(ProbeApp_NoneSeen), "NONE") == 0);
}

static void test_svc_list(void)
{
    CHECK(!probe_svc_in_overlay_list(0x00));
    CHECK(probe_svc_in_overlay_list(0x01) && probe_svc_in_overlay_list(0x29));
    CHECK(!probe_svc_in_overlay_list(0x2A) && !probe_svc_in_overlay_list(0x33));
    CHECK(probe_svc_in_overlay_list(0x34) && probe_svc_in_overlay_list(0x35) && !probe_svc_in_overlay_list(0x36));
    CHECK(probe_svc_in_overlay_list(0x40) && probe_svc_in_overlay_list(0x45) && !probe_svc_in_overlay_list(0x46));
    CHECK(probe_svc_in_overlay_list(0x51) && probe_svc_in_overlay_list(0x52) && !probe_svc_in_overlay_list(0x53));
    CHECK(!probe_svc_in_overlay_list(0x65));   // svcGetProcessList
}

static void test_status_lines(void)
{
    CHECK(probe_status_kind("sys-haze: running") == ProbeStatus_Running);
    CHECK(probe_status_kind("BAD-ONE: Not Started (stage load, rc 0x1234)") == ProbeStatus_NotStarted);
    CHECK(probe_status_kind("x: not listed (not ready after 5 s)") == ProbeStatus_NotListed);
    CHECK(probe_status_kind("not started but running?") == ProbeStatus_NotStarted);   // the failure wins
    CHECK(probe_status_kind("") == ProbeStatus_Other);
    CHECK(probe_status_kind(NULL) == ProbeStatus_Other);
    CHECK(strcmp(probe_status_kind_name(ProbeStatus_Running), "running") == 0);
    CHECK(strcmp(probe_status_kind_name(ProbeStatus_NotListed), "not-listed") == 0);
    CHECK(strcmp(probe_status_kind_name(ProbeStatus_NotStarted), "not-started") == 0);
    CHECK(strcmp(probe_status_kind_name(ProbeStatus_Other), "other") == 0);
}

static void test_led(void)
{
    ProbeLedPattern p;
    probe_led_pulse(&p, 3);
    CHECK(probe_led_pattern_ok(&p) && probe_led_pattern_finite(&p));
    CHECK(p.full_cycles == 3 && p.mini_cycles == 2);
    probe_led_pulse(&p, 99);   // clamped to the nibble
    CHECK(p.full_cycles == 15 && probe_led_pattern_ok(&p));
    probe_led_pulse(&p, 0);    // endless: valid, not finite
    CHECK(probe_led_pattern_ok(&p) && !probe_led_pattern_finite(&p));
    probe_led_off(&p);
    CHECK(probe_led_pattern_ok(&p) && probe_led_pattern_finite(&p));
    probe_led_pulse(&p, 2);
    p.intensity[1] = 16;
    CHECK(!probe_led_pattern_ok(&p));
    probe_led_pulse(&p, 2);
    p.mini_cycles = 17;
    CHECK(!probe_led_pattern_ok(&p));
    CHECK(!probe_led_pattern_ok(NULL) && !probe_led_pattern_finite(NULL));
    probe_led_pulse(NULL, 1);
    probe_led_off(NULL);
}

static void test_home_verdict(void)
{
    CHECK(probe_home_verdict(0x1234, 0, 3) == ProbeHome_Refused);
    CHECK(probe_home_verdict(0, 0, 0) == ProbeHome_Unknown);
    CHECK(probe_home_verdict(0, 0, 2) == ProbeHome_Blocked);
    CHECK(probe_home_verdict(0, 1, 2) == ProbeHome_NotBlocked);
    CHECK(strcmp(probe_home_verdict_name(ProbeHome_Blocked), "BLOCKED") == 0);
    CHECK(strcmp(probe_home_verdict_name(ProbeHome_NotBlocked), "NOT-BLOCKED") == 0);
    CHECK(strcmp(probe_home_verdict_name(ProbeHome_Unknown), "UNKNOWN") == 0);
    CHECK(strcmp(probe_home_verdict_name(ProbeHome_Refused), "REFUSED") == 0);
}

int main(void)
{
    test_lines();
    test_levels();
    test_block();
    test_rc();
    test_services();
    test_verdict();
    test_app_agreement();
    test_svc_list();
    test_status_lines();
    test_led();
    test_home_verdict();
    CHECK_DONE("probe");
}
