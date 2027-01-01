// lantern_pin — TLS to a server whose key a person pinned (SPEC.md § 5.3): a
// server at home, with a certificate no authority vouches for. The key of the
// certificate (SHA-256 of its DER SubjectPublicKeyInfo) is compared right after
// the handshake, and a server with another one is closed on before anything is
// written to it. Its certificate, its name and its dates are not looked at: the
// key is the whole proof, and the handshake proves the server holds it.
//
// With mbedTLS (devkitPro's switch-mbedtls), not the console's ssl service: the
// service gives no certificate once its authority check is off, so it cannot
// pin one. Never on a Switch 2 yet (no mbedTLS in the kaiHEN plugin): opening
// fails with a sentence saying so.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bl_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LANTERN_PIN_SIZE 32

struct lantern_pin_state;

typedef struct {
    BlIo    under;                  // the bytes' stream (bl_tcp_io)
    uint8_t pin[LANTERN_PIN_SIZE];
    bool    changed;                // the last open met another key than the pinned one
    struct lantern_pin_state *state;   // on the heap while open, NULL otherwise
} LanternPinTls;

// A pin as lantern.json writes it (the `spki` of a server): 64 hex digits.
bool lantern_pin_of_hex(uint8_t pin[LANTERN_PIN_SIZE], const char *hex);

// The pin of a certificate's DER SubjectPublicKeyInfo.
bool lantern_pin_of_key(uint8_t pin[LANTERN_PIN_SIZE], const void *spki, size_t len);

// The stream to a pinned server over `under`. `tls` lives as long as the stream
// and starts zeroed or closed.
BlIo lantern_pin_io(LanternPinTls *tls, BlIo under, const uint8_t pin[LANTERN_PIN_SIZE]);

#ifdef __cplusplus
}
#endif
