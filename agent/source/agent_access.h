// agent_access — whether a homebrew may relay through the agent, and what the
// agent keeps to honour the parent's decisions: who is waiting for one, and
// the retained documents each app has left on the broker, to clear them when
// it is revoked. The files are bl_grants.h's; reading and writing them is the
// main loop's. No libnx: host-tested (tests/agent).
//
// In this order, for the module a homebrew asks:
//   1. its registry says `publish=0`: Off (the homebrew's own switch);
//   2. the parent refused it: Revoked;
//   3. one of Boréale's apps (Pulka), installed with `publish=1`: admitted
//      without a question, under its name alone;
//   4. allowed under the caller's identity: admitted, with the rights given;
//      allowed under another one: OtherProgram;
//   5. no decision: Pending.
// Pending and OtherProgram note a request.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "bl_grants.h"
#include "bl_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AgentRegistry_Absent,   // no file, not readable, or its .nro is gone
    AgentRegistry_On,       // bl_app_unlocks(), the .nro there
    AgentRegistry_Off,      // read, and `publish` is not 1
} AgentRegistry;

#define AGENT_TOPICS            128   // retained documents kept track of
#define AGENT_TOPICS_PER_MODULE 16    // past it, another app's retained document is refused
#define AGENT_TOPICS_FILE       BL_LINK_CONF_DIR "/relay-topics.txt"
#define AGENT_TOPICS_SCHEMA     1
#define AGENT_TOPICS_TEXT       (AGENT_TOPICS * (BL_APP_MODULE_MAX + BL_RELAY_SUB_MAX + 8) + 64)

typedef struct {
    char module[BL_APP_MODULE_MAX];   // "": free
    char sub[BL_RELAY_SUB_MAX];
} AgentTopic;

typedef struct {
    BlGrants   grants;
    BlRequests requests;
    bool       requests_dirty;   // to write
    bool       requests_newer;   // the file is a newer agent's: not written over
    AgentTopic topics[AGENT_TOPICS];
    bool       topics_dirty;
    bool       topics_newer;
    BlActivities activity;         // when each app last spoke (bl_grants.h)
    bool         activity_dirty;   // to write
    bool         activity_newer;   // the file is a newer agent's: not written over
} AgentAccess;

// Boréale's own apps that relay.
bool agent_access_ours(const char *module);

// Ok with the rights, or why not. `*by_grant`: it is the parent's decision
// that admits it (false for one of ours, admitted by its registry).
BlRelayReason agent_access_decide(const AgentAccess *a, const char *module, AgentRegistry registry, const char *identity,
                                  bool *publish, bool *orders, bool *by_grant);

// A retained document accepted from `module`: false when it cannot be kept
// track of, and so could not be cleared later.
bool agent_access_remember(AgentAccess *a, const char *module, const char *sub);
// The next retained document of a revoked app, at or after `*at`; false: none.
bool agent_access_to_clear(const AgentAccess *a, size_t *at, char *module, size_t module_cap, char *sub, size_t sub_cap);
// The broker has its empty payload.
void agent_access_cleared(AgentAccess *a, const char *module, const char *sub);

// The topics' file: `schema=1`, then one `topic=<module>/<sub>` a line.
void agent_access_topics_parse(AgentAccess *a, const char *text, size_t len);
size_t agent_access_topics_write(const AgentAccess *a, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
