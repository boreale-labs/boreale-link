// sync_system: what the system document says of the agent's build and of the
// newest releases it saw, the part Home Assistant compares.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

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

int main(void)
{
    test_agent_source();
    test_latest_agent();
    return CHECK_DONE("system: assertions passed");
}
