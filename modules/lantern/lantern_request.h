// lantern_request — one request to a Lantern server from C, with what an app
// left of its access: the token, and the device key that signs (SPEC.md §
// 5.4). A GET (the handshake) or a POST whose body is read in pieces from the
// card (an app's backup, § 9.5). For the console's agent; the apps have the
// SDK. No allocation; the Ed25519 is Monocypher's (third_party/monocypher).
//
// The stream is the caller's (bl_tls_io or bl_tcp_io): the certificate is
// checked there, against the console's store or a PEM file, and a server that
// fails the check is not talked to. A key a person pinned cannot be checked
// there: with `pinned`, nothing is opened or sent.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "bl_http.h"
#include "bl_sign.h"

#ifdef __cplusplus
extern "C" {
#endif

// A SHA-256 of a whole buffer: libnx's sha256CalculateHash on the console.
typedef void (*LanternSha256)(void *dst, const void *src, size_t len);

typedef struct {
    uint8_t secret[64];
    char    keyid[BL_SIGN_KEYID_MAX];
} LanternKey;

// The key of lantern.json: its seed as 64 hex digits. False when it is not one.
// Wipe the key once the sending is over.
bool lantern_key_of_seed(LanternKey *key, const char *seed_hex, LanternSha256 sha256);
void lantern_key_wipe(LanternKey *key);

// What the signature base and the headers need: a token of 512 characters at most.
#define LANTERN_SCRATCH_SIZE 1536
// The buffer a request and its body pass through; a smaller one works too, down
// to what the head takes.
#define LANTERN_BUF_SIZE     16384

typedef struct {
    BlHttpIoFn        open_io;    // the stream to `url`: TLS when url->tls
    void             *io_ctx;
    const BlUrl      *url;
    const char       *path;       // from the authority on, the query included: "/api/lantern/v1/…"
    const char       *token;
    bool              pinned;     // the person pinned this server's key: nothing is sent
    const LanternKey *key;        // NULL: a bearer-only access
    int64_t           created;    // the time signed, POSIX seconds
    uint8_t           nonce[16];  // random, new for each request
    const char       *headers;    // more header lines, each ended by CRLF; NULL: none
    // A body makes it a POST. Its size and SHA-256 are told before it is sent:
    // a server that finds other bytes refuses them (422).
    BlHttpRead        read_body;
    void             *body_ctx;
    uint64_t          body_size;
    const uint8_t    *body_sha256;
    const char       *user_agent;
    int               timeout_ms;  // one wait; 0: 10 s
    int               total_ms;    // the whole exchange; 0: no bound
    char             *buf;         // LANTERN_BUF_SIZE
    size_t            buf_size;
    char             *scratch;     // LANTERN_SCRATCH_SIZE, wiped
    size_t            scratch_size;
    char             *answer;      // the answer's body, '\0' ended and cut at its size; NULL: not read
    size_t            answer_size;
} LanternRequest;

// True when the server answered: `out->status`, `out->date` and `answer` say
// what. Never tried twice (a signature is taken once).
bool lantern_request(const LanternRequest *rq, BlHttpResult *out);

// read_body over an open FILE*.
long lantern_read_file(void *file, void *buf, size_t len);

#ifdef __cplusplus
}
#endif
