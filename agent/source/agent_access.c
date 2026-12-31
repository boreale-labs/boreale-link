// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_access.h"

#include <stdio.h>
#include <string.h>

#include "bl_kv.h"

bool agent_access_ours(const char *module)
{
    return module && !strcmp(module, "pulka");
}

BlRelayReason agent_access_decide(const AgentAccess *a, const char *module, AgentRegistry registry, const char *identity,
                                  bool *publish, bool *orders, bool *by_grant)
{
    *publish = *orders = *by_grant = false;
    if (registry == AgentRegistry_Off) return BlRelayReason_Off;
    const BlGrant *g = bl_grants_find(&a->grants, module);
    if (g && !g->allowed) return BlRelayReason_Revoked;
    if (agent_access_ours(module) && registry == AgentRegistry_On) {
        *publish = *orders = true;
        return BlRelayReason_Ok;
    }
    if (!g) return BlRelayReason_Pending;
    if (!bl_grant_has_program(g, identity)) return BlRelayReason_OtherProgram;
    if (!g->publish && !g->orders) return BlRelayReason_Revoked;   // allowed to do nothing
    *publish = g->publish;
    *orders = g->orders;
    *by_grant = true;
    return BlRelayReason_Ok;
}

// `<name>/set`: an order's topic.
static bool order_sub(const char *sub)
{
    const char *slash = strchr(sub, '/');
    return slash && !strcmp(slash, "/set");
}

bool agent_access_remember(AgentAccess *a, const char *module, const char *sub)
{
    AgentTopic *free_at = NULL;
    size_t mine = 0;
    for (int i = 0; i < AGENT_TOPICS; i++) {
        AgentTopic *t = &a->topics[i];
        if (!t->module[0]) {
            if (!free_at) free_at = t;
            continue;
        }
        if (strcmp(t->module, module)) continue;
        if (!strcmp(t->sub, sub)) return true;
        if (order_sub(t->sub) == order_sub(sub)) mine++;
    }
    if (!free_at || mine >= AGENT_TOPICS_PER_MODULE) return false;
    snprintf(free_at->module, sizeof(free_at->module), "%s", module);
    snprintf(free_at->sub, sizeof(free_at->sub), "%s", sub);
    a->topics_dirty = true;
    return true;
}

bool agent_access_to_clear(const AgentAccess *a, size_t *at, char *module, size_t module_cap, char *sub, size_t sub_cap)
{
    for (size_t i = *at; i < AGENT_TOPICS; i++) {
        const AgentTopic *t = &a->topics[i];
        if (!t->module[0]) continue;
        // Only an explicit refusal: a file that did not read clears nothing.
        const BlGrant *g = bl_grants_find(&a->grants, t->module);
        if (!g || g->allowed) continue;
        snprintf(module, module_cap, "%s", t->module);
        snprintf(sub, sub_cap, "%s", t->sub);
        *at = i;
        return true;
    }
    return false;
}

void agent_access_cleared(AgentAccess *a, const char *module, const char *sub)
{
    for (int i = 0; i < AGENT_TOPICS; i++) {
        AgentTopic *t = &a->topics[i];
        if (strcmp(t->module, module) || strcmp(t->sub, sub)) continue;
        memset(t, 0, sizeof(*t));
        a->topics_dirty = true;
        return;
    }
}

static AgentDone *find_done(const AgentAccess *a, const char *module, const char *sub)
{
    for (int i = 0; i < AGENT_DONE; i++) {
        const AgentDone *d = &a->done[i];
        if (d->module[0] && !strcmp(d->module, module) && !strcmp(d->sub, sub)) return (AgentDone *)d;
    }
    return NULL;
}

static AgentDone *keep_done(AgentAccess *a, const char *module, const char *sub, uint32_t hash, bool empty)
{
    AgentDone *d = find_done(a, module, sub);
    for (int i = 0; i < AGENT_DONE && !d; i++)
        if (!a->done[i].module[0]) d = &a->done[i];
    if (!d) d = &a->done[a->done_next++ % AGENT_DONE];
    snprintf(d->module, sizeof(d->module), "%s", module);
    snprintf(d->sub, sizeof(d->sub), "%s", sub);
    d->hash = hash;
    d->empty = empty;
    return d;
}

void agent_access_done(AgentAccess *a, const char *module, const char *sub, uint32_t hash)
{
    keep_done(a, module, sub, hash, true);
    a->topics_dirty = true;
}

bool agent_access_was_done(const AgentAccess *a, const char *module, const char *sub, uint32_t hash)
{
    const AgentDone *d = find_done(a, module, sub);
    return d && d->hash == hash;
}

bool agent_access_to_empty(const AgentAccess *a, size_t *at, char *module, size_t module_cap, char *sub, size_t sub_cap)
{
    for (size_t i = *at; i < AGENT_DONE; i++) {
        const AgentDone *d = &a->done[i];
        if (!d->module[0] || !d->empty) continue;
        snprintf(module, module_cap, "%s", d->module);
        snprintf(sub, sub_cap, "%s", d->sub);
        *at = i;
        return true;
    }
    return false;
}

void agent_access_emptied(AgentAccess *a, const char *module, const char *sub)
{
    AgentDone *d = find_done(a, module, sub);
    if (!d || !d->empty) return;
    d->empty = false;
    a->topics_dirty = true;
}

static void on_topic(void *ctx, const char *key, const char *value)
{
    AgentAccess *a = (AgentAccess *)ctx;
    char module[BL_APP_MODULE_MAX];
    const char *sub = NULL;
    if (!strcmp(key, "topic") && bl_relay_split(value, module, sizeof(module), &sub)) agent_access_remember(a, module, sub);
    unsigned hash = 0, empty = 0;
    int at = 0;
    if (!strcmp(key, "done") && sscanf(value, "%8x,%1u,%n", &hash, &empty, &at) == 2 && at &&
        bl_relay_split(value + at, module, sizeof(module), &sub))
        keep_done(a, module, sub, hash, empty != 0);
}

void agent_access_topics_parse(AgentAccess *a, const char *text, size_t len)
{
    memset(a->topics, 0, sizeof(a->topics));
    memset(a->done, 0, sizeof(a->done));
    a->done_next = 0;
    a->topics_newer = false;
    if (len) {
        a->topics_newer = bl_kv_schema(text, len) != 0 && bl_kv_schema(text, len) > AGENT_TOPICS_SCHEMA;
        if (!a->topics_newer) bl_kv_each(text, len, on_topic, a);
    }
    a->topics_dirty = false;
}

size_t agent_access_topics_write(const AgentAccess *a, char *out, size_t cap)
{
    int n = snprintf(out, cap, "schema=%d\n", AGENT_TOPICS_SCHEMA);
    if (n < 0 || (size_t)n >= cap) return 0;
    size_t len = (size_t)n;
    for (int i = 0; i < AGENT_TOPICS; i++) {
        const AgentTopic *t = &a->topics[i];
        if (!t->module[0]) continue;
        n = snprintf(out + len, cap - len, "topic=%s/%s\n", t->module, t->sub);
        if (n < 0 || (size_t)n >= cap - len) return 0;
        len += (size_t)n;
    }
    for (int i = 0; i < AGENT_DONE; i++) {
        const AgentDone *d = &a->done[i];
        if (!d->module[0]) continue;
        n = snprintf(out + len, cap - len, "done=%08x,%u,%s/%s\n", (unsigned)d->hash, d->empty ? 1u : 0u, d->module, d->sub);
        if (n < 0 || (size_t)n >= cap - len) return 0;
        len += (size_t)n;
    }
    return len;
}
