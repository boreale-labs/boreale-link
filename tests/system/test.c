// sync_system: what the system document says of the agent's build and of the
// newest releases it saw, the part Home Assistant compares.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "sync_discovery.h"
#include "sync_system.h"
#include "check.h"

static char out[4096];

static const char *build(const SyncSystem *s)
{
    CHECK(sync_system_build(s, out, sizeof(out)) == strlen(out));
    return out;
}

static void test_agent_source(void)
{
    SyncSystem s = { .agent_version = "0.4.0", .agent_build = "0.4.0-pr101+1f0a059",
                     .agent_source = "boreale-link", .agent_channel = "pr" };
    CHECK(strstr(build(&s), "\"agent\":\"0.4.0\",\"agent_build\":\"0.4.0-pr101+1f0a059\","
                            "\"agent_source\":\"boreale-link\",\"agent_channel\":\"pr\"}"));
    CHECK(strstr(out, "{\"schema\":1,"));   // keys were added: the schema stays
    // A build that does not say where it comes from: null, never a guess.
    s.agent_source = "";
    s.agent_channel = NULL;
    CHECK(strstr(build(&s), "\"agent_source\":null,\"agent_channel\":null}"));
}

static void test_latest_agent(void)
{
    BlLatest l;
    bl_latest_defaults(&l);
    SyncSystem s = { .agent_version = "0.4.0", .latest = &l };
    CHECK(strstr(build(&s), "\"integration\":null,\"agent\":null}"));   // not read yet
    snprintf(l.agent, sizeof(l.agent), "0.5.0");
    CHECK(strstr(build(&s), "\"integration\":null,\"agent\":\"0.5.0\"}"));
    SyncConf c;
    sync_conf_defaults(&c);
    c.publish_hardware = false;   // `latest` goes with the hardware, the agent's own version stays
    s.conf = &c;
    s.agent_source = "boreale-link";
    CHECK(!strstr(build(&s), "\"latest\"") && strstr(out, "\"agent_source\":\"boreale-link\""));
    s.conf = NULL;
    s.latest = NULL;              // no checks: no object at all
    CHECK(!strstr(build(&s), "\"latest\""));
}

static void test_switch2(void)
{
    static const SysInfo si = { .hos_version = MAKEHOSVERSION(23, 0, 1), .kaihen_marker = true };
    static ConsoleLive live;
    console_live_init(&live);
    SyncSystem s = { .sys = &si, .live = &live, .hekate = "6.5.4" };
    // Before the first console read: the marker is enough.
    CHECK(strstr(build(&s), "\"platform\":\"switch2\""));
    CHECK(strstr(out, "\"model\":\"switch2\"") && strstr(out, "\"hekate\":null,\"kaihen\":null"));
    CHECK(strstr(out, "\"atmosphere\":null"));
    live.model = ConsoleModel_Switch2;
    snprintf(live.kaihen, sizeof(live.kaihen), "20261219.1");
    CHECK(strstr(build(&s), "\"kaihen\":\"20261219.1\",\"kaihen_fork\":\"unknown\""));
    snprintf(live.kaihen_fork, sizeof(live.kaihen_fork), "sean");
    CHECK(strstr(build(&s), "\"kaihen_fork\":\"sean\""));
    SyncDevice dev;
    sync_device_of(&si, &live, &dev);
    CHECK(!strcmp(dev.kaihen, "20261219.1 (Sean)"));
    // Hardware not published: what the console is stays, the rest goes.
    SyncConf c;
    sync_conf_defaults(&c);
    c.publish_hardware = false;
    s.conf = &c;
    CHECK(strstr(build(&s), "\"platform\":\"switch2\"") && strstr(out, "\"kaihen\":null,\"kaihen_fork\":null") &&
          strstr(out, "\"model\":null"));
}

static void test_switch1_unchanged(void)
{
    // A Switch 1 whose card carries a /kaihen folder stays a Switch.
    static const SysInfo si = { .is_atmosphere = true, .kaihen_marker = true };
    static ConsoleLive live;
    console_live_init(&live);
    live.model = ConsoleModel_Oled;
    SyncSystem s = { .sys = &si, .live = &live, .hekate = "6.5.4" };
    CHECK(strstr(build(&s), "\"platform\":\"switch\"") && strstr(out, "\"model\":\"oled\""));
    CHECK(strstr(out, "\"hekate\":\"6.5.4\"") && !strstr(out, "kaihen"));   // no kaihen_fork either
}

static void test_kaihen_fork(void)
{
    CHECK(!strcmp(console_kaihen_fork(true, "dev"), "okaihen"));
    CHECK(!strcmp(console_kaihen_fork(true, "20261219.1"), "okaihen"));   // the running HEN wins over the card
    CHECK(!strcmp(console_kaihen_fork(false, "20261208.1"), "sean"));
    CHECK(!strcmp(console_kaihen_fork(false, "20261201"), "ouncebrew"));
    CHECK(!strcmp(console_kaihen_fork(false, "20261201.1"), "unknown"));   // both released it
    CHECK(!strcmp(console_kaihen_fork(false, "dev"), "unknown"));
    CHECK(!strcmp(console_kaihen_fork(false, ""), "unknown"));
    // Semver releases are the original's, Sean's fork having stopped on dates.
    CHECK(!strcmp(console_kaihen_fork(false, "1.0.0"), "ouncebrew"));
    CHECK(!strcmp(console_kaihen_fork(false, "1.2.10"), "ouncebrew"));
    CHECK(!strcmp(console_kaihen_fork(false, "1.0"), "unknown"));
}

static void test_kaihen_support(void)
{
    // The running HEN decides: protocol 15 is 1.0.0's.
    CHECK(console_kaihen_support(15, "1.0.0") == ConsoleKaihen_Ok);
    CHECK(console_kaihen_support(16, "") == ConsoleKaihen_Ok);
    CHECK(console_kaihen_support(14, "20261219.1") == ConsoleKaihen_Old);
    CHECK(console_kaihen_support(13, "") == ConsoleKaihen_Old);
    // A newer card under an older HEN: the console has not been restarted.
    CHECK(console_kaihen_support(14, "1.0.0") == ConsoleKaihen_Restart);
    // HEN not asked: a dated release is old; nothing else is claimed. 1.0.0
    // sorts below every date as a number, and is not one.
    CHECK(console_kaihen_support(0, "20261219.1") == ConsoleKaihen_Old);
    CHECK(console_kaihen_support(0, "20261201") == ConsoleKaihen_Old);
    CHECK(console_kaihen_support(0, "1.0.0") == ConsoleKaihen_Unknown);
    CHECK(console_kaihen_support(0, "0.9.0") == ConsoleKaihen_Old);
    CHECK(console_kaihen_support(14, "0.9.0") == ConsoleKaihen_Old);
    CHECK(console_kaihen_support(0, "dev") == ConsoleKaihen_Unknown);
    CHECK(console_kaihen_support(0, "") == ConsoleKaihen_Unknown);
    CHECK(console_kaihen_support(0, NULL) == ConsoleKaihen_Unknown);
}

static void test_kaihen_version(void)
{
    char v[32];
    const char *doc = "{\n  \"version\": \"20261219.1\",\n  \"components\": [{\"version\": \"1.0\"}]\n}\n";
    CHECK(console_kaihen_version(doc, strlen(doc), v) && !strcmp(v, "20261219.1"));
    CHECK(!console_kaihen_version("{}", 2, v) && !v[0]);
    CHECK(!console_kaihen_version("{\"version\": 3}", 14, v));
    CHECK(!console_kaihen_version("{\"version\": \"2026", 17, v));
    CHECK(!console_kaihen_version("{\"version\":\"\"}", 14, v));
}

int main(void)
{
    test_agent_source();
    test_latest_agent();
    test_switch2();
    test_switch1_unchanged();
    test_kaihen_version();
    test_kaihen_fork();
    test_kaihen_support();
    return CHECK_DONE("system: assertions passed");
}
