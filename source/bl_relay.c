// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_relay.h"

#include <stdio.h>
#include <string.h>

#include "bl_app.h"

// The levels of the console itself, published by the agent only, then the names
// kept for Boréale programs. `pulka` is not in it: Pulka relays under it.
static const char *const RESERVED[] = {"availability", "capabilities", "system",  "icon",  "integration", "notices",
                                       "boreale",      "lantern",      "sillage", "bivouac", "atlas",     "aurore"};

BlRelayReason bl_relay_module_reason(const char *module)
{
    if (!bl_app_module_valid(module)) return BlRelayReason_NameInvalid;
    for (size_t i = 0; i < sizeof(RESERVED) / sizeof(RESERVED[0]); i++)
        if (!strcmp(module, RESERVED[i])) return BlRelayReason_NameReserved;
    return BlRelayReason_Ok;
}

bool bl_relay_module_ok(const char *module)
{
    return bl_relay_module_reason(module) == BlRelayReason_Ok;
}

const char *bl_relay_reason_text(uint16_t reason)
{
    switch (reason) {
    case BlRelayReason_Ok:           return "Connected.";
    case BlRelayReason_Unsaid:       return "Refused without a reason: update the agent.";
    case BlRelayReason_AppTooOld:    return "Update this app.";
    case BlRelayReason_AgentTooOld:  return "Update the agent.";
    case BlRelayReason_NameInvalid:  return "This app's name is not valid: tell its author.";
    case BlRelayReason_NameReserved: return "This app's name is reserved: tell its author.";
    case BlRelayReason_Pending:      return "Waiting for a parent: allow this app in PlayGuard or Pulka.";
    case BlRelayReason_Revoked:      return "A parent refused this app. PlayGuard or Pulka can allow it again.";
    case BlRelayReason_OtherProgram: return "This name was allowed to another program: allow it again.";
    case BlRelayReason_AlreadyOpen:  return "Another copy of this app is already connected.";
    case BlRelayReason_NoRoom:       return "Two apps already use the link: close one.";
    case BlRelayReason_Off:          return "The link is switched off for this app.";
    default:                         return "Refused by a newer agent: update this app.";
    }
}

uint16_t bl_relay_negotiate(uint16_t app_min, uint16_t app_max, uint16_t agent_min, uint16_t agent_max,
                            BlRelayReason *reason)
{
    BlRelayReason why = BlRelayReason_Ok;
    uint16_t chosen = 0;
    if (app_max < agent_min) why = BlRelayReason_AppTooOld;
    else if (app_min > agent_max) why = BlRelayReason_AgentTooOld;
    else if (app_min > app_max) why = BlRelayReason_AppTooOld;
    else chosen = app_max < agent_max ? app_max : agent_max;
    if (reason) *reason = why;
    return chosen;
}

bool bl_relay_open_reply_read(const void *buf, size_t len, BlRelayOpenReply *out)
{
    memset(out, 0, sizeof(*out));
    uint32_t size = 0;
    if (!buf || len < BL_RELAY_OPEN_REPLY_MIN) return false;
    memcpy(&size, buf, sizeof(size));
    if (size < BL_RELAY_OPEN_REPLY_MIN) return false;
    size_t n = size < len ? size : len;
    if (n > sizeof(*out)) n = sizeof(*out);
    memcpy(out, buf, n);
    out->console_id[BL_RELAY_ID_LEN] = '\0';
    return true;
}

static bool sub_char(char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' ||
           ch == '.';
}

bool bl_relay_sub_ok(const char *sub)
{
    if (!sub || !*sub || strlen(sub) >= BL_RELAY_SUB_MAX) return false;
    const char *level = sub;
    for (const char *p = sub;; p++) {
        if (*p == '/' || *p == '\0') {
            const size_t n = (size_t)(p - level);
            if (n == 0) return false;                                  // "", leading, trailing or doubled '/'
            if (n == 1 && level[0] == '.') return false;
            if (n == 2 && level[0] == '.' && level[1] == '.') return false;
            if (*p == '\0') return true;
            level = p + 1;
        } else if (!sub_char(*p)) {
            return false;
        }
    }
}

bool bl_relay_topic(const char *module, const char *sub, char *out, size_t cap)
{
    if (!bl_relay_module_ok(module) || !bl_relay_sub_ok(sub)) return false;
    const int n = snprintf(out, cap, "%s/%s", module, sub);
    return n > 0 && (size_t)n < cap;
}

bool bl_relay_split(const char *rel, char *module, size_t module_cap, const char **sub)
{
    if (!rel) return false;
    const char *slash = strchr(rel, '/');
    if (!slash) return false;
    const size_t n = (size_t)(slash - rel);
    if (n == 0 || n >= module_cap || n >= BL_APP_MODULE_MAX) return false;
    memcpy(module, rel, n);
    module[n] = '\0';
    if (!bl_relay_module_ok(module) || !bl_relay_sub_ok(slash + 1)) return false;
    if (sub) *sub = slash + 1;
    return true;
}

void bl_relay_queue_init(BlRelayQueue *q)
{
    memset(q, 0, sizeof(*q));
}

bool bl_relay_queue_push(BlRelayQueue *q, const char *sub, const void *payload, size_t len, bool retained)
{
    if (q->count >= BL_RELAY_QUEUE || !bl_relay_sub_ok(sub) || len > BL_RELAY_ORDER_MAX || (len && !payload)) {
        q->refused++;
        return false;
    }
    BlRelayOrder *o = &q->items[(q->head + q->count) % BL_RELAY_QUEUE];
    memset(o, 0, sizeof(*o));
    snprintf(o->sub, sizeof(o->sub), "%s", sub);
    if (len) memcpy(o->payload, payload, len);
    o->len = (uint16_t)len;
    o->retained = retained ? 1 : 0;
    q->count++;
    return true;
}

bool bl_relay_queue_pop(BlRelayQueue *q, BlRelayOrder *out)
{
    if (q->count == 0) return false;
    *out = q->items[q->head];
    q->head = (uint8_t)((q->head + 1) % BL_RELAY_QUEUE);
    q->count--;
    return true;
}

size_t bl_relay_encode_publish(const char *sub, const void *payload, size_t len, bool retained, void *out, size_t cap)
{
    if (!bl_relay_sub_ok(sub) || len > BL_RELAY_PAYLOAD_MAX || (len && !payload)) return 0;
    const size_t sub_len = strlen(sub);
    const size_t total = 1 + sub_len + 1 + len;
    if (!out || total > cap) return 0;
    uint8_t *b = (uint8_t *)out;
    b[0] = retained ? 1 : 0;
    memcpy(b + 1, sub, sub_len + 1);
    if (len) memcpy(b + 1 + sub_len + 1, payload, len);
    return total;
}

bool bl_relay_decode_order(const void *buf, size_t len, const char **sub, const void **payload, size_t *payload_len,
                           bool *retained)
{
    if (!buf || len < 3) return false;
    const char *b = (const char *)buf;
    const char *s = b + 1;
    const size_t max_sub = len - 1;
    const size_t sub_len = strnlen(s, max_sub);
    if (sub_len == max_sub || !bl_relay_sub_ok(s)) return false;   // no NUL, or a topic that is not allowed
    const size_t n = len - 1 - sub_len - 1;
    if (n > BL_RELAY_ORDER_MAX) return false;
    if (sub) *sub = s;
    if (payload) *payload = s + sub_len + 1;
    if (payload_len) *payload_len = n;
    if (retained) *retained = (b[0] & 1) != 0;
    return true;
}
