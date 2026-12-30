// agent_outbox — the backups apps left waiting (boreale-kit's core/outbox.h):
// the agent sends one when its app no longer holds it, with the access the app
// sealed in lantern.json, then erases the bytes. It never has the key the
// backup is encrypted with. No libnx: the console's side is AgentOutboxEnv.
//
// The contract with an app: it holds its homebrew's box on bl:link
// (BlRelayCmd_OutboxHold) before it writes or reads it, and waits while the
// answer says busy. A hold stops a sending under way; what an app then sends
// again is the same bytes, which a server keeps once (SPEC.md L-9.5-9).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bl_net.h"
#include "lantern_request.h"
#include "sealed_box.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *root;   // the SD card's, its slash included: "sdmc:/"
    void       *ctx;    // of every callback

    // The console's (agent_outbox_platform: outbox_platform.c, or the made-up
    // console's).
    const SealedCrypto *crypto;
    LanternSha256       sha256;
    bool (*console_key)(uint8_t key[16]);   // device_key_of(BOREALE_KEY)
    void (*random)(void *dst, size_t len);

    // The agent's.
    int64_t (*now)(void *ctx);                              // POSIX seconds, 0: not known yet
    bool    (*ready)(void *ctx);                            // the network is up, no game in front, not asked to leave
    bool    (*begin)(void *ctx, const char *homebrew);      // false: held by its app
    bool    (*held)(void *ctx, const char *homebrew);
    void    (*end)(void *ctx);
    void    (*hide)(void *ctx, const char *host);           // a server's host, kept out of the journal (may be NULL)
    // The stream to a server; NULL: bl_tls_io or bl_tcp_io.
    BlIo    (*io)(void *ctx, bool tls);
} AgentOutboxEnv;

// Fills the console's members.
void agent_outbox_platform(AgentOutboxEnv *env);

// One round over every homebrew's box. True while one is due: the caller then
// keeps the network up and reads what is in front, for `ready`.
bool agent_outbox_step(const AgentOutboxEnv *env);

// Seconds to wait after `tries` failed ones: 1, 5 and 30 minutes, then each hour.
int64_t agent_outbox_delay(uint32_t tries);

#ifdef __cplusplus
}
#endif
