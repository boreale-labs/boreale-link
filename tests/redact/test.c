// bl_redact: the marks, the values given (whole, cut, changed) and the
// addresses known by their shape. Lines as the agent and the library write them.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "bl_redact.h"
#include "check.h"

static BlRedact g_r;

static bool becomes(const char *text, const char *want)
{
    char out[512];
    const size_t n = bl_redact(&g_r, text, out, sizeof(out));
    if (n == strlen(out) && !strcmp(out, want)) return true;
    printf("  \"%s\"\n  gave \"%s\"\n  not  \"%s\"\n", text, out, want);
    return false;
}
static bool same(const char *text) { return becomes(text, text); }

static void test_given(void)
{
    memset(&g_r, 0, sizeof(g_r));
    CHECK(same("started (mqtt.example.org:8883, tls)"));   // nothing given yet
    bl_redact_add(&g_r, BlRedact_Broker, "mqtt.example.org");
    bl_redact_add(&g_r, BlRedact_Id, "0a1b2c3d");
    bl_redact_add(&g_r, BlRedact_Id, "deadbeef");
    bl_redact_add(&g_r, BlRedact_Id, "");
    bl_redact_add(&g_r, BlRedact_Broker, NULL);
    CHECK(g_r.count == 3);
    // main.c's lines, and the library's.
    CHECK(becomes("started (mqtt.example.org:8883, tls)", "started (<broker>:8883, tls)"));
    CHECK(becomes("sync.conf 9 B, link.conf 9 B: read, link on, MQTT.example.org:1883 tcp, policy 0",
                  "sync.conf 9 B, link.conf 9 B: read, link on, <broker>:1883 tcp, policy 0"));
    CHECK(becomes("engine: base home/0a1b2c3d, client agent", "engine: base home/<id>, client agent"));
    CHECK(becomes("console id 0a1b2c3d made from the NAND; it was deadbeef: published as the former id",
                  "console id <id> made from the NAND; it was <id>: published as the former id"));
    CHECK(becomes("link.conf says 'deadbeef', the NAND says 0a1b2c3d, set:sys read", "link.conf says '<id>', the NAND says <id>, set:sys read"));
    CHECK(becomes("remote link: cannot find mqtt.example.org: no address", "remote link: cannot find <broker>: no address"));
    CHECK(becomes("resolving mqtt.example.org failed in 12 ms (gai -2)", "resolving <broker> failed in 12 ms (gai -2)"));
    CHECK(becomes("publish homeassistant/device/boreale_0a1b2c3d/config: 9 B", "publish homeassistant/device/boreale_<id>/config: 9 B"));
    CHECK(becomes("publish home/0a1b2c3d/system: 9 B, retained", "publish home/<id>/system: 9 B, retained"));
    // Inside another word: not it.
    CHECK(same("build 0a1b2c3d4e"));
    CHECK(same("resolving my-mqtt.example.org"));
}

static void test_cut(void)
{
    static const char LONG[] = "a-very-long-name-for-a-broker-of-mine.with-another-long-part.and-one-more.example.org";
    char line[256], want[256];
    memset(&g_r, 0, sizeof(g_r));
    bl_redact_add(&g_r, BlRedact_Broker, LONG);
    snprintf(line, sizeof(line), "attempt 1: %.64s:%u, version 5.0", LONG, 1883u);
    CHECK(becomes(line, "attempt 1: <broker>:1883, version 5.0"));
    snprintf(want, sizeof(want), "failed: cannot find %.48s (was connecting)", LONG);
    CHECK(becomes(want, "failed: cannot find <broker> (was connecting)"));
    CHECK(becomes("cannot find a-very-lo", "cannot find <broker>"));
    CHECK(same("cannot find a-very-lo else"));
    // The mark itself cut, and no room at all.
    char out[8];
    CHECK(bl_redact(&g_r, LONG, out, sizeof(out)) == 7 && !strcmp(out, "<broker"));
    CHECK(bl_redact(&g_r, LONG, out, 1) == 0 && !out[0]);
    CHECK(bl_redact(&g_r, LONG, out, 0) == 0);
}

static void test_table(void)
{
    char name[32];
    memset(&g_r, 0, sizeof(g_r));
    bl_redact_add(&g_r, BlRedact_Broker, "first.example");
    bl_redact_add(&g_r, BlRedact_Broker, "nas");
    // The address before is still hidden, and one given again is not the oldest any more.
    CHECK(becomes("first.example then nas", "<broker> then <broker>"));
    bl_redact_add(&g_r, BlRedact_Broker, "first.example");
    CHECK(g_r.count == 2);
    for (int i = 0; i < BL_REDACT_WORDS - 1; i++) {
        snprintf(name, sizeof(name), "host%d.example", i);
        bl_redact_add(&g_r, BlRedact_Broker, name);
    }
    CHECK(g_r.count == BL_REDACT_WORDS);
    CHECK(becomes("first.example, nas, host0.example, host10.example", "<broker>, nas, <broker>, <broker>"));
}

static void test_shapes(void)
{
    memset(&g_r, 0, sizeof(g_r));
    CHECK(becomes("to 192.168.1.20:1883", "to <lan-ip>:1883"));
    CHECK(becomes("10.0.0.2, 172.16.0.1, 172.32.0.1, 203.0.113.7.", "<lan-ip>, <lan-ip>, <ip>, <ip>."));
    CHECK(same("127.0.0.1, 0.0.0.0, 1.2.3.4.5, 1.2.3.4b, 1.2.3, 300.1.1.1, 1234.1.1.1"));
    CHECK(becomes("from 02:00:5e:10:00:01 now", "from <mac> now"));
    CHECK(becomes("[2001:db8::1]:1883, fe80::1: gone", "[<ip>]:1883, <ip>: gone"));
    CHECK(becomes("2001:db8:0:0:0:0:0:1", "<ip>"));
    CHECK(same("at 10:42:07, rc 0x1015, 5:6, set:sys, bl:link, ab::cd"));
    CHECK(becomes("ntp nas.local: sample, Broker.LAN. too", "ntp <lan-host>: sample, <lan-host>. too"));
    CHECK(same("ntp pool.ntp.org, github.com, sync.conf, latest.conf"));
    CHECK(becomes("filter boreale/0a1b2c3d/+/set, playguard/deadbeef/x, boreale_0a1b2c3d", "filter boreale/<id>/+/set, playguard/<id>/x, boreale_<id>"));
    CHECK(same("now playing 0100AAAA00001000, boreale/link/state, errno 12345678"));
    CHECK(same(""));
}

int main(void)
{
    test_given();
    test_cut();
    test_table();
    test_shapes();
    return CHECK_DONE("redact: assertions passed");
}
