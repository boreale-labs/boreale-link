// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_link_conf.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static void copy(char *dst, size_t cap, const char *src)
{
    snprintf(dst, cap, "%s", src);
}

void bl_link_conf_defaults(BlLinkConf *c)
{
    memset(c, 0, sizeof(*c));
    c->port = 1883;
    copy(c->topic_prefix, sizeof(c->topic_prefix), "boreale");
    copy(c->discovery_prefix, sizeof(c->discovery_prefix), "homeassistant");
    bl_kv_file_init(&c->file, c->kept, sizeof(c->kept));
    c->file.schema = BL_LINK_CONF_SCHEMA;
}

bool bl_link_id_valid(const char *id)
{
    if (!id || strlen(id) != BL_LINK_ID_LEN) return false;
    for (const char *p = id; *p; p++)
        if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return false;
    return true;
}

bool bl_link_prefix_valid(const char *s)
{
    if (!s || !*s) return false;
    for (const char *p = s; *p; p++) {
        const char ch = *p;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
            return false;
    }
    return true;
}

const char *bl_link_mqtt_name(BlLinkMqtt v)
{
    switch (v) {
        case BlLinkMqtt_V5: return "5";
        case BlLinkMqtt_V311: return "3.1.1";
        default: return "auto";
    }
}

static void str_field(char *dst, size_t cap, const char *value)
{
    if (strlen(value) < cap) copy(dst, cap, value);
}

static void prefix_field(char *dst, size_t cap, const char *value)
{
    if (strlen(value) < cap && bl_link_prefix_valid(value)) copy(dst, cap, value);
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    BlLinkConf *c = (BlLinkConf *)ctx;
    uint32_t u = 0;
    bool b = false;
    c->read = true;
    if (!strcmp(key, "enabled")) {
        if (bl_parse_bool(value, &b)) c->enabled = b;
    } else if (!strcmp(key, "host")) {
        str_field(c->host, sizeof(c->host), value);
    } else if (!strcmp(key, "port")) {
        if (bl_parse_uint(value, 1, 65535, &u)) c->port = (uint16_t)u;
    } else if (!strcmp(key, "tls")) {
        if (bl_parse_bool(value, &b)) c->tls = b;
    } else if (!strcmp(key, "ca_file")) {
        str_field(c->ca_file, sizeof(c->ca_file), value);
    } else if (!strcmp(key, "mqtt_version")) {
        if (!strcmp(value, "auto")) c->mqtt_version = BlLinkMqtt_Auto;
        else if (!strcmp(value, "5") || !strcmp(value, "5.0")) c->mqtt_version = BlLinkMqtt_V5;
        else if (!strcmp(value, "3.1.1") || !strcmp(value, "4")) c->mqtt_version = BlLinkMqtt_V311;
    } else if (!strcmp(key, "username")) {
        str_field(c->username, sizeof(c->username), value);
    } else if (!strcmp(key, "password")) {
        str_field(c->password, sizeof(c->password), value);
    } else if (!strcmp(key, "password_box")) {
        str_field(c->password_box, sizeof(c->password_box), value);
    } else if (!strcmp(key, "allow_anonymous")) {
        if (bl_parse_bool(value, &b)) c->allow_anonymous = b;
    } else if (!strcmp(key, "clear_broker")) {
        str_field(c->clear_broker, sizeof(c->clear_broker), value);
    } else if (!strcmp(key, "console_id")) {
        if (bl_link_id_valid(value)) copy(c->console_id, sizeof(c->console_id), value);
    } else if (!strcmp(key, "console_name")) {
        str_field(c->console_name, sizeof(c->console_name), value);
    } else if (!strcmp(key, "topic_prefix")) {
        prefix_field(c->topic_prefix, sizeof(c->topic_prefix), value);
    } else if (!strcmp(key, "discovery_prefix")) {
        prefix_field(c->discovery_prefix, sizeof(c->discovery_prefix), value);
    } else {
        bl_kv_keep(&c->file, key, value);
    }
}

void bl_link_conf_parse(BlLinkConf *c, const char *text, size_t len)
{
    bl_kv_file_init(&c->file, c->kept, sizeof(c->kept));   // a copied BlLinkConf: its own buffer
    bl_kv_read(&c->file, text, len, on_kv, c);
    // A password typed by hand beside a box is the newer one.
    if (c->password[0]) c->password_box[0] = '\0';
    c->opened[0] = '\0';
}

// The box is still the password's: never unlocked and nothing typed, or
// unlocked and unchanged.
static bool keeps_box(const BlLinkConf *c)
{
    return c->password_box[0] && !strcmp(c->password, c->opened);
}

BlLinkPassword bl_link_conf_password(const BlLinkConf *c)
{
    if (keeps_box(c)) return c->opened[0] ? BlLinkPassword_Sealed : BlLinkPassword_Locked;
    return c->password[0] ? BlLinkPassword_Clear : BlLinkPassword_None;
}

static void wipe(void *p, size_t n)
{
    volatile char *b = (volatile char *)p;
    while (n--) *b++ = 0;
}

BlLinkPassword bl_link_conf_unlock(BlLinkConf *c, const BlLinkKey *key)
{
    char clear[BL_LINK_PASS_MAX] = "";
    if (keeps_box(c) && !c->opened[0] && key && key->open &&
        key->open(key->ctx, c->password_box, clear, sizeof(clear)) && clear[0] && memchr(clear, '\0', sizeof(clear))) {
        copy(c->password, sizeof(c->password), clear);
        copy(c->opened, sizeof(c->opened), clear);
    }
    wipe(clear, sizeof(clear));
    return bl_link_conf_password(c);
}

bool bl_link_conf_set_password(BlLinkConf *c, const char *password)
{
    if (strlen(password) >= sizeof(c->password)) return false;
    copy(c->password, sizeof(c->password), password);
    c->password_box[0] = '\0';
    c->opened[0] = '\0';
    return true;
}

bool bl_link_conf_seal(BlLinkConf *c, const BlLinkKey *key)
{
    if (!bl_link_conf_may_write(c)) return false;
    if (bl_link_conf_password(c) == BlLinkPassword_Sealed) return true;
    if (!c->password[0] || !key || !key->seal || !key->open) return false;
    char box[BL_LINK_BOX_MAX] = "", back[BL_LINK_PASS_MAX] = "";
    const bool ok = key->seal(key->ctx, c->password, box, sizeof(box)) && !strncmp(box, "v1:", 3) &&
                    memchr(box, '\0', sizeof(box)) && !strpbrk(box, "\r\n") &&
                    key->open(key->ctx, box, back, sizeof(back)) && !strcmp(back, c->password);
    if (ok) {
        copy(c->password_box, sizeof(c->password_box), box);
        copy(c->opened, sizeof(c->opened), c->password);
    }
    wipe(back, sizeof(back));
    return ok;
}

static void clear_key(const BlLinkConf *c, char *out, size_t cap)
{
    snprintf(out, cap, "%s:%u", c->host, (unsigned)c->port);
}

bool bl_link_conf_clear_accepted(const BlLinkConf *c)
{
    char now[sizeof(c->clear_broker)];
    clear_key(c, now, sizeof(now));
    return !c->tls && c->host[0] && !strcasecmp(c->clear_broker, now);
}

bool bl_link_conf_accept_clear(BlLinkConf *c)
{
    if (c->tls || !c->host[0]) return false;
    clear_key(c, c->clear_broker, sizeof(c->clear_broker));
    return true;
}

void bl_link_conf_forget_clear(BlLinkConf *c)
{
    c->clear_broker[0] = '\0';
}

bool bl_link_conf_may_write(const BlLinkConf *c)
{
    return bl_kv_may_rewrite(&c->file, BL_LINK_CONF_SCHEMA);
}

size_t bl_link_conf_write(const BlLinkConf *c, char *out, size_t cap)
{
    const bool sealed = keeps_box(c);
    const bool clear = bl_link_conf_clear_accepted(c);   // another address, or TLS: it asks again
    const int n = snprintf(out, cap,
        "# Boréale: the MQTT broker every homebrew of the console shares. Written\n"
        "# by the homebrew whose screen sets it (PlayGuard's Remote access); it can\n"
        "# also be edited by hand. Keep this file private. A password typed after\n"
        "# password= replaces the sealed one of password_box=, which only this\n"
        "# console opens.\n"
        "schema=%u\n"
        "enabled=%d\n"
        "host=%s\n"
        "port=%u\n"
        "tls=%d\n"
        "ca_file=%s\n"
        "mqtt_version=%s\n"
        "username=%s\n"
        "password=%s\n"
        "%s%s%s"
        "allow_anonymous=%d\n"
        "console_id=%s\n"
        "console_name=%s\n"
        "topic_prefix=%s\n"
        "discovery_prefix=%s\n"
        "%s%s%s",
        sealed ? 2u : 1u, c->enabled, c->host, (unsigned)c->port, c->tls, c->ca_file,
        bl_link_mqtt_name(c->mqtt_version), c->username, sealed ? "" : c->password,
        sealed ? "password_box=" : "", sealed ? c->password_box : "", sealed ? "\n" : "",
        c->allow_anonymous, c->console_id,
        c->console_name, c->topic_prefix, c->discovery_prefix,
        clear ? "clear_broker=" : "", clear ? c->clear_broker : "", clear ? "\n" : "");
    if (n < 0 || (size_t)n >= cap) return 0;
    BlKvFile kept = c->file;
    kept.kept = (char *)c->kept;   // this BlLinkConf's lines, even copied from another one
    return bl_kv_write_kept(&kept, out, cap, (size_t)n);
}
