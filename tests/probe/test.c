// probe_text: the log line writer, the Result names and the verdict of the console probe.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include "probe_menu.h"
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

// ---- the screen (probe_menu) ----

static void test_trials_and_mask(void)
{
    CHECK(PROBE_TEST_COUNT <= PROBE_TEST_MAX && PROBE_TEST_COUNT <= 32);
    CHECK(probe_test_index("T21") < PROBE_TEST_COUNT && probe_test_index("T99") == PROBE_TEST_COUNT && probe_test_index(NULL) == PROBE_TEST_COUNT);
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++)   // every id once
        for (size_t j = i + 1; j < PROBE_TEST_COUNT; j++) CHECK(strcmp(PROBE_TESTS[i].id, PROBE_TESTS[j].id) != 0);
    const size_t t0 = probe_test_index("T0"), t20 = probe_test_index("T20"), t21 = probe_test_index("T21"), t13 = probe_test_index("T13");
    CHECK(PROBE_TESTS[t0].locked && !probe_test_acts(t0));
    CHECK(probe_test_acts(t20) && probe_test_acts(t21) && !probe_test_acts(t13));
    CHECK(!probe_test_acts(PROBE_TEST_COUNT));

    // The defaults: the reads, never a trial that acts, never one that waits for a person.
    const ProbeMask d = probe_mask_defaults();
    CHECK(probe_mask_has(d, t0) && probe_mask_has(d, probe_test_index("T1")));
    CHECK(!probe_mask_has(d, t20) && !probe_mask_has(d, t21) && !probe_mask_has(d, t13));
    for (size_t i = 0; i < PROBE_TEST_COUNT; i++) CHECK(!(probe_mask_has(d, i) && PROBE_TESTS[i].person));
    // "Every read" adds the watch, still not the ones that act.
    const ProbeMask r = probe_mask_reads();
    CHECK(probe_mask_has(r, t13) && !probe_mask_has(r, t20) && !probe_mask_has(r, t21));
    // A locked trial cannot be unticked; another toggles.
    CHECK(probe_mask_toggle(d, t0) == d);
    CHECK(!probe_mask_has(probe_mask_toggle(d, probe_test_index("T1")), probe_test_index("T1")));
    CHECK(probe_mask_toggle(d, 99) == d);
    CHECK(probe_mask_count(d) > 5 && probe_mask_seconds(d) < 30 && probe_mask_seconds(probe_mask_toggle(d, t21)) > probe_mask_seconds(d));
}

static void test_conf(void)
{
    ProbeConf c;
    probe_conf_parse(&c, NULL, 0);
    CHECK(!c.found && c.may_write && c.mask == probe_mask_defaults() && c.ui == ProbeUi_Auto);

    // A saved selection; T21 (acts) is never read back, T0 stays, unknown ids are dropped, an unknown key is kept.
    const char *text = "schema=1\ntests=T1, T3,T21,T99,T13\nui=off\nfuture=yes\n";
    probe_conf_parse(&c, text, strlen(text));
    CHECK(c.found && c.may_write && c.ui == ProbeUi_Off);
    CHECK(probe_mask_has(c.mask, probe_test_index("T0")) && probe_mask_has(c.mask, probe_test_index("T1")));
    CHECK(probe_mask_has(c.mask, probe_test_index("T3")) && probe_mask_has(c.mask, probe_test_index("T13")));
    CHECK(!probe_mask_has(c.mask, probe_test_index("T21")) && !probe_mask_has(c.mask, probe_test_index("T2")));
    char out[512];
    ProbeMask want = c.mask | ((ProbeMask)1u << probe_test_index("T20"));   // the screen ticked T20 for this run only
    size_t n = probe_conf_write(&c, want, out, sizeof(out));
    CHECK(n > 0 && strstr(out, "schema=1\n") && strstr(out, "tests=T1,T3,T13\n") && strstr(out, "ui=off\n") && strstr(out, "future=yes\n"));
    CHECK(!strstr(out, "T20") && !strstr(out, "T21"));
    ProbeConf back;
    probe_conf_parse(&back, out, n);
    CHECK(back.mask == c.mask && back.ui == ProbeUi_Off);
    CHECK(probe_conf_write(&c, want, out, 10) == 0);   // does not fit

    // acts= is the explicit consent of a headless run: only trials that act, kept on a rewrite.
    const char *acts = "schema=1\ntests=T1\nacts=T20, T1,T21\n";
    probe_conf_parse(&c, acts, strlen(acts));
    CHECK(c.acts == (((ProbeMask)1u << probe_test_index("T20")) | ((ProbeMask)1u << probe_test_index("T21"))));
    CHECK(!probe_mask_has(c.mask, probe_test_index("T20")));
    n = probe_conf_write(&c, c.mask, out, sizeof(out));
    CHECK(n > 0 && strstr(out, "acts=T20,T21") && strstr(out, "tests=T1\n"));

    // A newer schema: read for nothing, never written over.
    const char *newer = "schema=2\ntests=T1\nui=on\n";
    probe_conf_parse(&c, newer, strlen(newer));
    CHECK(c.found && !c.may_write && c.mask == probe_mask_defaults() && c.ui == ProbeUi_Auto);
    // An unreadable schema is taken as newer too.
    const char *junk = "schema=abc\ntests=T1\n";
    probe_conf_parse(&c, junk, strlen(junk));
    CHECK(!c.may_write && c.mask == probe_mask_defaults());
    // Garbage values: the defaults of each key.
    const char *bad = "tests=\nui=sideways\n";
    probe_conf_parse(&c, bad, strlen(bad));
    CHECK(c.may_write && c.ui == ProbeUi_Auto && probe_mask_count(c.mask) == 1);   // an empty list: only the locked trial
}

static void test_ui_wanted(void)
{
    CHECK(probe_ui_wanted(ProbeUi_Auto, NULL, true));            // a proven screen: always
    CHECK(probe_ui_wanted(ProbeUi_Auto, "begin\n", true));
    CHECK(probe_ui_wanted(ProbeUi_Auto, NULL, false));           // never started: try it
    CHECK(probe_ui_wanted(ProbeUi_Auto, "ok\n", false));
    CHECK(probe_ui_wanted(ProbeUi_Auto, "done\n", false));
    CHECK(!probe_ui_wanted(ProbeUi_Auto, "begin\n", false));     // the last start froze: headless
    CHECK(probe_ui_wanted(ProbeUi_On, "begin\n", false));        // forced
    CHECK(!probe_ui_wanted(ProbeUi_Off, "ok\n", true));
}

static void test_run(void)
{
    Mem m = {{0}, 0, 0};
    ProbeLog log;
    probe_log_init(&log, mem_sink, &m, fake_clock);
    ProbeRun run;
    probe_run_init(&run, probe_mask_defaults());
    const size_t t1 = probe_test_index("T1"), t2 = probe_test_index("T2"), t3 = probe_test_index("T3"), t20 = probe_test_index("T20");
    CHECK(run.status[t1] == ProbeRun_Pending && run.status[t20] == ProbeRun_Off && run.current == PROBE_TEST_COUNT);

    probe_logl(&log, ProbeLevel_Error, "before the trial: not counted");
    probe_run_begin(&run, t1, &log);
    CHECK(run.status[t1] == ProbeRun_Running && run.current == t1);
    probe_log(&log, "fine");
    probe_logl(&log, ProbeLevel_Warning, "refused");
    probe_run_result(&run, t1, "%s", "PARTIAL");
    probe_run_end(&run, t1, &log, false, 12);
    CHECK(run.status[t1] == ProbeRun_Warn && run.warnings[t1] == 1 && run.errors[t1] == 0 && run.ms[t1] == 12);
    CHECK(strcmp(run.result[t1], "PARTIAL") == 0);

    probe_run_begin(&run, t2, &log);
    probe_logl(&log, ProbeLevel_Error, "boom");
    probe_logl(&log, ProbeLevel_Warning, "and a warning");
    probe_run_end(&run, t2, &log, false, 3);
    CHECK(run.status[t2] == ProbeRun_Fail && run.errors[t2] == 1 && run.warnings[t2] == 1);

    probe_run_begin(&run, t3, &log);
    probe_run_end(&run, t3, &log, true, 1);
    CHECK(run.status[t3] == ProbeRun_Skipped && run.total_ms == 16);
    CHECK(probe_run_worst(&run) == ProbeRun_Fail);
    CHECK(strcmp(probe_run_status_name(ProbeRun_Warn), "WARN") == 0 && strcmp(probe_run_status_name(ProbeRun_Fail), "FAIL") == 0);
    probe_run_begin(&run, 99, &log);   // out of range: ignored
    probe_run_end(&run, 99, &log, false, 1);
    probe_run_result(&run, 99, "x");

    // The tail keeps the newest lines, without the time prefix or the line break.
    probe_run_tail(&run, "[   1234 ms] I T1 pctl:s rc=7\n", 30);
    CHECK(strcmp(run.tail[0], "I T1 pctl:s rc=7") == 0 && run.tail_total == 1);
    for (int i = 0; i < 10; i++) {
        char l[40];
        int k = snprintf(l, sizeof(l), "I line %d\n", i);
        probe_run_tail(&run, l, (size_t)k);
    }
    CHECK(run.tail_total == 11);
    char longline[200];
    memset(longline, 'x', sizeof(longline));
    probe_run_tail(&run, longline, sizeof(longline));
    CHECK(strlen(run.tail[(run.tail_total - 1) % PROBE_TAIL_LINES]) == PROBE_TAIL_WIDTH);
}

static void test_frames(void)
{
    char out[4096];
    const size_t t21 = probe_test_index("T21");
    size_t n = probe_ui_menu(out, sizeof(out), "switch2", "1.2.3", probe_mask_defaults(), t21, "SD: ready");
    CHECK(n == strlen(out) && n > 0);
    CHECK(strstr(out, "(switch2)") && strstr(out, "1.2.3") && strstr(out, "> [ ] T21"));
    CHECK(strstr(out, "[*] T0") && strstr(out, "[x] T1") && strstr(out, "SD: ready"));
    CHECK(strstr(out, "ignore the HOME button"));   // the warning of the trial under the cursor
    CHECK(strstr(out, "Up/Down"));
    int lines = 0;
    for (const char *p = out; *p; p++) lines += *p == '\n';
    CHECK(lines <= 40);                              // fits the console's 45 rows
    // No line wider than 80 columns.
    size_t col = 0;
    for (const char *p = out; *p; p++) {
        if (*p == '\n') col = 0;
        else CHECK(++col <= 80);
    }
    // Tiny buffer: cut, never overrun.
    char tiny[40];
    n = probe_ui_menu(tiny, sizeof(tiny), "switch", "0", 0, 0, NULL);
    CHECK(n < sizeof(tiny) && strlen(tiny) == n);

    char conf[1024];
    CHECK(probe_ui_confirm(conf, sizeof(conf), t21) > 0 && strstr(conf, "not a read") && strstr(conf, "B  leave it unticked"));
    CHECK(probe_ui_confirm(conf, sizeof(conf), probe_test_index("T1")) == 0);

    Mem m = {{0}, 0, 0};
    ProbeLog log;
    probe_log_init(&log, mem_sink, &m, NULL);
    ProbeRun run;
    probe_run_init(&run, probe_mask_defaults());
    const size_t t1 = probe_test_index("T1");
    probe_run_begin(&run, t1, &log);
    probe_run_result(&run, t1, "GO");
    probe_run_tail(&run, "I T1 verdict=GO\n", 16);
    n = probe_ui_run(out, sizeof(out), "switch", &run, false, NULL);
    CHECK(n > 0 && strstr(out, "running") && strstr(out, "T1") && strstr(out, "..."));
    CHECK(strstr(out, "I T1 verdict=GO") && strstr(out, "B skips") && !strstr(out, "T20"));
    probe_run_end(&run, t1, &log, false, 5);
    n = probe_ui_run(out, sizeof(out), "switch", &run, true, "sdmc:/config/boreale/probe");
    CHECK(strstr(out, "finished") && strstr(out, "Result: ok") && strstr(out, "sdmc:/config/boreale/probe") && strstr(out, "+ quit"));

    char rep[2048];
    n = probe_report(rep, sizeof(rep), "switch2", "9.9", &run, 42);
    CHECK(n > 0 && strstr(rep, "(switch2)") && strstr(rep, "42 lines") && strstr(rep, "T1   ok") && strstr(rep, "GO  -  "));
    CHECK(strstr(rep, "T21  off") && strstr(rep, "Overall: ok"));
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
    test_trials_and_mask();
    test_conf();
    test_ui_wanted();
    test_run();
    test_frames();
    CHECK_DONE("probe");
}
