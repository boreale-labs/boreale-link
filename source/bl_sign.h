// bl_sign — what a request to a Lantern server carries: its token, the digest
// of its body and the signature of its device key (Lantern SPEC.md § 5.4, RFC
// 9421), written as header lines for bl_http; and the two things around it, a
// server's address taken apart and the server's Date read. Text only: the
// SHA-256 and the Ed25519 are the caller's, nothing is allocated or kept, and
// no file or network is touched. The bytes are those of the specification's
// vectors/signatures.json.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_SIGN_NONCE_MAX 65   // 22 to 64 characters of base64url
#define BL_SIGN_KEYID_MAX 44   // the base64url of a SHA-256, no padding

// An address, "http://host[:port]" or https, as a request needs it.
typedef struct {
    bool     tls;
    uint16_t port;
    char     host[128];       // to connect to: lower case, an IPv6 without its brackets
    char     authority[144];  // Host and @target-uri: the port only when not the scheme's
    char     prefix[96];      // what follows the authority, no trailing slash: "" most of the time
} BlUrl;

// False for anything else, a user in the address or a part too long included.
bool bl_url_split(const char *url, BlUrl *out);

// base64url without padding; the length written, 0 when `cap` is too small.
size_t bl_base64url(const uint8_t *data, size_t len, char *out, size_t cap);

typedef struct {
    const char    *method;       // "GET", "POST": in capitals
    const char    *target_uri;   // absolute, exactly as sent
    const char    *token;        // NULL: no Authorization (the poll of a pairing)
    const uint8_t *body_sha256;  // 32 bytes of the body to come, NULL: no body
    // The signature; `sign` NULL sends a bearer-only request.
    void         (*sign)(void *ctx, const uint8_t *msg, size_t len, uint8_t signature[64]);
    void          *sign_ctx;
    const char    *keyid;        // the key's thumbprint
    const char    *nonce;        // new for each request, 16 random bytes at least, in base64url
    int64_t        created;      // POSIX seconds
} BlSignReq;

// Writes "Authorization", "Content-Digest", "Signature-Input" and "Signature",
// those that apply, each ended by CRLF. `scratch` holds the signature base (the
// token is in it): it is wiped before returning. The length of `headers`
// written; 0 when something is missing, holds a line break or does not fit,
// and then `headers` is empty.
size_t bl_sign_headers(const BlSignReq *rq, char *scratch, size_t scratch_size, char *headers, size_t cap);

// An HTTP Date ("Sun, 06 Nov 1994 08:49:37 GMT") as POSIX seconds, -1 when it
// is not one. A console's clock is often wrong: a server that refuses a
// signature as expired says its own time there (L-5.4-8).
int64_t bl_http_date(const char *date);

#ifdef __cplusplus
}
#endif
