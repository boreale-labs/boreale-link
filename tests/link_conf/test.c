// bl_link_conf: the shared broker settings, read, checked and written back
// with the keys a version does not know.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "bl_link_conf.h"
#include "check.h"

static int contains(const char *text, const char *part)
{
    return strstr(text, part) != NULL;
}

static void test_defaults(void)
{
    BlLinkConf c;
    bl_link_conf_defaults(&c);
    CHECK(!c.enabled && !c.host[0] && c.port == 1883 && !c.tls && c.mqtt_version == BlLinkMqtt_Auto);
    CHECK(!strcmp(c.topic_prefix, "boreale") && !strcmp(c.discovery_prefix, "homeassistant"));
    CHECK(!c.read && !c.console_id[0] && bl_link_conf_may_write(&c));
    char out[2048];
    const size_t n = bl_link_conf_write(&c, out, sizeof(out));
    CHECK(n > 0 && contains(out, "schema=1\n") && contains(out, "port=1883\n") && !contains(out, "\npassword_box=") && contains(out, "mqtt_version=auto\n"));
    CHECK(bl_link_conf_write(&c, out, 40) == 0);   // too small
}

static void test_round_trip(void)
{
    const char text[] =
        "schema=1\nenabled=1\nhost=mqtt.lan\nport=8883\ntls=yes\nca_file=config/boreale/ca.pem\n"
        "mqtt_version=3.1.1\nusername=console\npassword=p=ss word#1\nallow_anonymous=0\n"
        "console_id=5a0c3e11\nconsole_name=Salon\ntopic_prefix=home_switch\ndiscovery_prefix=ha\n"
        "future_key=42\n";
    BlLinkConf c;
    bl_link_conf_defaults(&c);
    bl_link_conf_parse(&c, text, strlen(text));
    CHECK(c.read && c.enabled && !strcmp(c.host, "mqtt.lan") && c.port == 8883 && c.tls);
    CHECK(!strcmp(c.ca_file, "config/boreale/ca.pem") && c.mqtt_version == BlLinkMqtt_V311);
    CHECK(!strcmp(c.username, "console") && !strcmp(c.password, "p=ss word#1") && !c.allow_anonymous);
    CHECK(!strcmp(c.console_id, "5a0c3e11") && !strcmp(c.console_name, "Salon"));
    CHECK(!strcmp(c.topic_prefix, "home_switch") && !strcmp(c.discovery_prefix, "ha"));
    CHECK(bl_link_conf_may_write(&c));
    // Written back: its own keys, then the one it does not know, as read.
    BlLinkConf copy = c;   // a copy keeps its kept lines
    char out[2048];
    CHECK(bl_link_conf_write(&copy, out, sizeof(out)) > 0);
    CHECK(contains(out, "password=p=ss word#1\n") && contains(out, "future_key=42\n"));
    BlLinkConf again;
    bl_link_conf_defaults(&again);
    bl_link_conf_parse(&again, out, strlen(out));
    CHECK(!strcmp(again.host, "mqtt.lan") && again.port == 8883 && !strcmp(again.console_id, "5a0c3e11"));
    CHECK(contains(again.kept, "future_key=42\n"));
}

static void test_bad_values(void)
{
    // Out of range or malformed: the default stays.
    const char text[] = "port=0\nport=70000\ntls=maybe\nconsole_id=5A0C3E11\nconsole_id=123\n"
                        "topic_prefix=a/b\ndiscovery_prefix=\nmqtt_version=6\n";
    BlLinkConf c;
    bl_link_conf_defaults(&c);
    bl_link_conf_parse(&c, text, strlen(text));
    CHECK(c.port == 1883 && !c.tls && !c.console_id[0] && c.mqtt_version == BlLinkMqtt_Auto);
    CHECK(!strcmp(c.topic_prefix, "boreale") && !strcmp(c.discovery_prefix, "homeassistant"));
    CHECK(bl_link_id_valid("5a0c3e11") && !bl_link_id_valid("5a0c3e1g") && !bl_link_id_valid(NULL));
    CHECK(bl_link_prefix_valid("boreale-2_x") && !bl_link_prefix_valid("a b") && !bl_link_prefix_valid(""));
}

static void test_newer_schema(void)
{
    // A newer version's file: read for what is known, never written over.
    const char text[] = "schema=3\nhost=broker.lan\nenabled=1\n";
    BlLinkConf c;
    bl_link_conf_defaults(&c);
    bl_link_conf_parse(&c, text, strlen(text));
    CHECK(c.enabled && !strcmp(c.host, "broker.lan") && c.file.schema == 3 && !bl_link_conf_may_write(&c));
    // A line too long to read: not written over either (it would be lost).
    char longer[700] = "host=a\nnote=";
    memset(longer + strlen(longer), 'x', 600);
    longer[sizeof(longer) - 1] = '\0';
    bl_link_conf_defaults(&c);
    bl_link_conf_parse(&c, longer, strlen(longer));
    CHECK(!strcmp(c.host, "a") && c.file.skipped == 1 && !bl_link_conf_may_write(&c));
    // No schema line: a file written before it, schema 1.
    const char old[] = "host=old.lan\n";
    bl_link_conf_defaults(&c);
    bl_link_conf_parse(&c, old, strlen(old));
    CHECK(c.file.schema == 1 && bl_link_conf_may_write(&c));
}

// A stand-in for the console's key: "v1:<console>:<password backwards>".
static bool fake_seal(void *ctx, const char *clear, char *box, size_t cap)
{
    const size_t n = strlen(clear);
    int at = snprintf(box, cap, "v1:%s:", (const char *)ctx);
    if (at < 0 || (size_t)at + n >= cap) return false;
    for (size_t i = 0; i < n; i++) box[at++] = clear[n - 1 - i];
    box[at] = '\0';
    return true;
}

static bool fake_open(void *ctx, const char *box, char *clear, size_t cap)
{
    char head[32];
    const int at = snprintf(head, sizeof(head), "v1:%s:", (const char *)ctx);
    if (strncmp(box, head, (size_t)at)) return false;
    const size_t n = strlen(box + at);
    if (n >= cap) return false;
    for (size_t i = 0; i < n; i++) clear[i] = box[at + n - 1 - i];
    clear[n] = '\0';
    return true;
}

static bool wrong_seal(void *ctx, const char *clear, char *box, size_t cap)
{
    (void)clear;
    return fake_seal(ctx, "something else", box, cap);
}

static void parse(BlLinkConf *c, const char *text)
{
    bl_link_conf_defaults(c);
    bl_link_conf_parse(c, text, strlen(text));
}

static void test_sealed_password(void)
{
    const BlLinkKey mine = { fake_seal, fake_open, "mine" };
    const BlLinkKey other = { fake_seal, fake_open, "other" };
    BlLinkConf c;
    char out[2048], again[2048];

    // A file of today: plain, read without a key, written as schema 1.
    parse(&c, "schema=1\nhost=mqtt.lan\nusername=console\npassword=s3cret\n");
    CHECK(bl_link_conf_unlock(&c, &mine) == BlLinkPassword_Clear && !strcmp(c.password, "s3cret"));
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) > 0 && contains(out, "schema=1\n") && contains(out, "password=s3cret\n"));

    // Sealed: no plain password left, schema 2.
    CHECK(bl_link_conf_seal(&c, &mine) && bl_link_conf_password(&c) == BlLinkPassword_Sealed);
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) > 0);
    CHECK(contains(out, "schema=2\n") && contains(out, "password=\npassword_box=v1:mine:terc3s\n") && !contains(out, "s3cret"));
    CHECK(bl_link_conf_seal(&c, &mine));   // already: nothing to do

    // Read back: locked until opened, then written as it was.
    parse(&c, out);
    CHECK(bl_link_conf_password(&c) == BlLinkPassword_Locked && !c.password[0]);
    CHECK(bl_link_conf_unlock(&c, &mine) == BlLinkPassword_Sealed && !strcmp(c.password, "s3cret"));
    CHECK(bl_link_conf_write(&c, again, sizeof(again)) > 0 && !strcmp(out, again));

    // Another console's card, or no key: locked, and the box kept through a
    // rewrite so that the card still works back home.
    parse(&c, out);
    CHECK(bl_link_conf_unlock(&c, &other) == BlLinkPassword_Locked && !c.password[0]);
    CHECK(bl_link_conf_unlock(&c, NULL) == BlLinkPassword_Locked);
    CHECK(!bl_link_conf_seal(&c, &other));
    c.port = 8883;
    CHECK(bl_link_conf_write(&c, again, sizeof(again)) > 0 && contains(again, "password_box=v1:mine:terc3s\n"));
    // Typed again, by a program that sets the field itself or through the setter.
    strcpy(c.password, "typed");
    CHECK(bl_link_conf_password(&c) == BlLinkPassword_Clear);
    CHECK(bl_link_conf_write(&c, again, sizeof(again)) > 0 && contains(again, "schema=1\n") &&
          contains(again, "password=typed\n") && !contains(again, "\npassword_box="));

    // Changed or erased after opening: the box goes.
    parse(&c, out);
    bl_link_conf_unlock(&c, &mine);
    c.password[0] = '\0';
    CHECK(bl_link_conf_password(&c) == BlLinkPassword_None);
    CHECK(bl_link_conf_write(&c, again, sizeof(again)) > 0 && contains(again, "schema=1\n") && !contains(again, "\npassword_box="));
    parse(&c, out);
    CHECK(bl_link_conf_set_password(&c, "") && bl_link_conf_password(&c) == BlLinkPassword_None);
    char long_one[BL_LINK_PASS_MAX + 1];
    memset(long_one, 'x', sizeof(long_one));
    long_one[BL_LINK_PASS_MAX] = '\0';
    CHECK(!bl_link_conf_set_password(&c, long_one));

    // Typed by hand beside the box: it wins, and can be sealed in turn.
    parse(&c, "schema=2\npassword=hand\npassword_box=v1:mine:terc3s\n");
    CHECK(bl_link_conf_unlock(&c, &mine) == BlLinkPassword_Clear && !strcmp(c.password, "hand") && !c.password_box[0]);
    CHECK(bl_link_conf_seal(&c, &mine) && bl_link_conf_write(&c, again, sizeof(again)) > 0 && !contains(again, "=hand"));

    // A box that does not open to the password is not taken: the file keeps it.
    const BlLinkKey broken = { wrong_seal, fake_open, "mine" };
    parse(&c, "password=s3cret\n");
    CHECK(!bl_link_conf_seal(&c, &broken) && bl_link_conf_password(&c) == BlLinkPassword_Clear);
    // Nor without a key, without a password, or in a newer file.
    CHECK(!bl_link_conf_seal(&c, NULL));
    parse(&c, "host=a\n");
    CHECK(!bl_link_conf_seal(&c, &mine));
    parse(&c, "schema=3\npassword=s3cret\n");
    CHECK(!bl_link_conf_seal(&c, &mine));
}

static void test_clear_broker(void)
{
    BlLinkConf c;
    char out[2048];
    // A broker already set without TLS: nothing accepted, nothing added.
    parse(&c, "host=broker.lan\nport=1883\n");
    CHECK(!bl_link_conf_clear_accepted(&c));
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) && !contains(out, "clear_broker"));
    CHECK(bl_link_conf_accept_clear(&c) && bl_link_conf_clear_accepted(&c));
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) && contains(out, "clear_broker=broker.lan:1883\n") && contains(out, "schema=1\n"));
    parse(&c, out);
    CHECK(bl_link_conf_clear_accepted(&c));
    // Another port or host asks again, and the line goes at the next write.
    c.port = 1884;
    CHECK(!bl_link_conf_clear_accepted(&c));
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) && !contains(out, "clear_broker"));
    c.port = 1883;
    // TLS on: not accepted, and it asks again once turned off.
    c.tls = true;
    CHECK(!bl_link_conf_clear_accepted(&c) && !bl_link_conf_accept_clear(&c));
    CHECK(bl_link_conf_write(&c, out, sizeof(out)) && !contains(out, "clear_broker"));
    c.tls = false;
    bl_link_conf_forget_clear(&c);
    CHECK(!bl_link_conf_clear_accepted(&c));
}

int main(void)
{
    test_defaults();
    test_round_trip();
    test_bad_values();
    test_newer_schema();
    test_sealed_password();
    test_clear_broker();
    return CHECK_DONE("link_conf: all tests passed");
}
