// bl_relay_nx — the client of the agent's `bl:link` service (bl_relay.h): a
// homebrew that is open asks the agent that holds the console's broker
// connection to publish its documents and to hand back its orders, instead of
// opening a second connection. One session per process. Switch only: elsewhere
// `bl_relay_open` says the agent is not there, and the homebrew keeps its own
// connection.
//
// Not thread-safe: one thread drives it, as the session of bl_session.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "bl_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

// Whether an agent serves `bl:link` (the service is registered; sm is not
// asked for one that is not, it would wait until it is). On a Switch 2, whether
// HEN lists the agent's plugin (BL_RELAY_PLUGIN): one from before the relay is
// listed too, and `bl_relay_open` then fails.
bool bl_relay_available(void);

// Opens the session for `module` (a BL_APP-valid name) and says Hello.
// True when the agent accepted it: `reply->accepted` is then 1, and the
// homebrew publishes through it. False: no agent, another protocol, a module
// it refuses or no room (the reply, when given, says which); the homebrew
// keeps its own connection. `result` (may be NULL) gets the console's result
// code of the failing call, 0 otherwise.
bool bl_relay_open(const char *module, const char *version, BlRelayHelloReply *reply, uint32_t *result);

// The same, telling what the agent offers and why it refuses (Open). `name` is
// what the parent reads (NULL: the module), `features` the BL_RELAY_FEATURE_*
// the homebrew uses. With an agent from before Open, Hello is said instead:
// the reply then has protocol 1 and no limits (0), and a refusal's reason is
// Unsaid. `reply->reason` is Ok when the session is open; no agent leaves it
// Unsaid, with `bl_relay_available()` false. bl_relay_open goes through here.
bool bl_relay_open_app(const char *module, const char *version, const char *name, uint32_t features,
                       BlRelayOpenReply *reply, uint32_t *result);
bool bl_relay_connected(void);
void bl_relay_close(void);

// 0 or the console's result code; a call that fails because the agent went
// away ends the session (`bl_relay_connected` turns false).
uint32_t bl_relay_publish(const char *sub, const void *payload, size_t len, bool retained);
// The next order for this module: `*got` false when none waits. The pointers
// of `out` stay valid until the next call. `retained`: it waited at the broker
// while the app was closed; its `ts` says since when (docs/relay.md). An order
// is handed once: keep what you need of it.
typedef struct {
    uint8_t     buf[1 + BL_RELAY_SUB_MAX + BL_RELAY_ORDER_MAX];
    const char *sub;
    const void *payload;
    size_t      payload_len;
    bool        retained;
    bool        confirm;   // ask on the console first (BL_RELAY_FEATURE_CONFIRMS)
} BlRelayInOrder;
uint32_t bl_relay_pop_order(BlRelayInOrder *out, bool *got);
uint32_t bl_relay_status(BlRelayStatus *out);

// Managing the agent, on a session of their own (no module, no Hello): 0 or
// the console's result code. An agent from before them answers an error of
// the service (the command is unknown): it is too old, the caller says so.
// `Info`: whether it answers, its version and protocol. `Shutdown`: it leaves
// the broker (its last will says "offline") and stays away until `Resume` or
// its own restart: ask before stopping or replacing it. Two minutes later it
// comes back by itself (BL_RELAY_LEAVE_MS: whoever asked has crashed). Off the console they
// fail (an error code, an empty `out`).
uint32_t bl_relay_info(BlRelayInfo *out);
// The agent's whole version in `out` (Info's field cuts a full build at 23
// characters). An agent from before this command answers an error and `out`
// stays empty: use Info's.
uint32_t bl_relay_agent_version(char *out, size_t cap);
uint32_t bl_relay_shutdown(void);
uint32_t bl_relay_resume(void);

// The waiting backup of `homebrew` (boreale-kit's core/outbox.h), before an
// app writes or reads it: the agent leaves it alone, and stops a sending under
// way. `*busy` true: it has not let go yet, call again before touching the
// files. The hold lasts until bl_relay_outbox_release or the end of the
// process, on a session of its own. An error: no agent, or one that does not
// send backups (too old, or on a Switch 2): the app goes on as without one.
uint32_t bl_relay_outbox_hold(const char *homebrew, bool *busy);
void bl_relay_outbox_release(void);

#ifdef __cplusplus
}
#endif
