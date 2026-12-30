// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "lantern_request.h"

#include <stdio.h>
#include <string.h>

#include "../../third_party/monocypher/monocypher-ed25519.h"

static void wipe(void *p, size_t len)
{
    volatile char *v = (volatile char *)p;
    while (len--) *v++ = 0;
}

static int nibble(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool lantern_key_of_seed(LanternKey *key, const char *seed_hex, LanternSha256 sha256)
{
    memset(key, 0, sizeof(*key));
    if (!seed_hex || strlen(seed_hex) != 64) return false;
    uint8_t seed[32], public_key[32], digest[32];
    for (int i = 0; i < 32; i++) {
        const int hi = nibble(seed_hex[2 * i]), lo = nibble(seed_hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            wipe(seed, sizeof(seed));
            return false;
        }
        seed[i] = (uint8_t)(hi << 4 | lo);
    }
    crypto_ed25519_key_pair(key->secret, public_key, seed);   // wipes the seed
    sha256(digest, public_key, sizeof(public_key));
    bl_base64url(digest, sizeof(digest), key->keyid, sizeof(key->keyid));
    return true;
}

void lantern_key_wipe(LanternKey *key) { crypto_wipe(key, sizeof(*key)); }

static void sign(void *ctx, const uint8_t *msg, size_t len, uint8_t signature[64])
{
    crypto_ed25519_sign(signature, ((const LanternKey *)ctx)->secret, msg, len);
}

typedef struct {
    char  *text;
    size_t len, cap;
} Answer;

static bool keep(void *ctx, const char *data, size_t len)
{
    Answer *a = (Answer *)ctx;
    const size_t room = a->cap - 1 - a->len;
    const size_t n = len < room ? len : room;
    memcpy(a->text + a->len, data, n);
    a->len += n;
    a->text[a->len] = '\0';
    return n == len;
}

long lantern_read_file(void *file, void *buf, size_t len)
{
    return (long)fread(buf, 1, len, (FILE *)file);
}

static bool refuse(BlHttpResult *out, const char *what)
{
    snprintf(out->error, sizeof(out->error), "%s", what);
    return false;
}

bool lantern_request(const LanternRequest *rq, BlHttpResult *out)
{
    memset(out, 0, sizeof(*out));
    if (rq->pinned) return refuse(out, "the server's key is pinned: it cannot be checked here");
    if (rq->read_body && !rq->body_sha256) return refuse(out, "a body without its digest");
    char path[512], uri[672], nonce[BL_SIGN_NONCE_MAX];
    const int p = snprintf(path, sizeof(path), "%s%s", rq->url->prefix, rq->path);
    const int u = snprintf(uri, sizeof(uri), "%s://%s%s", rq->url->tls ? "https" : "http", rq->url->authority, path);
    if (p < 0 || (size_t)p >= sizeof(path) || u < 0 || (size_t)u >= sizeof(uri) || path[0] != '/' || strpbrk(path, " \r\n"))
        return refuse(out, "an address too long or not one");
    bl_base64url(rq->nonce, sizeof(rq->nonce), nonce, sizeof(nonce));

    const BlSignReq s = {
        .method = rq->read_body ? "POST" : "GET", .target_uri = uri, .token = rq->token,
        .body_sha256 = rq->read_body ? rq->body_sha256 : NULL, .sign = rq->key ? sign : NULL, .sign_ctx = (void *)rq->key,
        .keyid = rq->key ? rq->key->keyid : NULL, .nonce = nonce, .created = rq->created,
    };
    char headers[1280];
    size_t n = bl_sign_headers(&s, rq->scratch, rq->scratch_size, headers, sizeof(headers));
    // Nothing to write is not a failure: the look taken without a token.
    if ((!n && (rq->token || rq->read_body)) || (rq->headers && strlen(rq->headers) >= sizeof(headers) - n)) {
        wipe(headers, sizeof(headers));
        return refuse(out, "cannot write the request's headers");
    }
    if (rq->headers) memcpy(headers + n, rq->headers, strlen(rq->headers) + 1);

    Answer a = { rq->answer, 0, rq->answer_size };
    if (rq->answer && rq->answer_size) rq->answer[0] = '\0';
    const BlHttpReq h = {
        .host = rq->url->host, .port = rq->url->port, .path = path, .authority = rq->url->authority,
        .user_agent = rq->user_agent, .timeout_ms = rq->timeout_ms, .total_ms = rq->total_ms,
        .method = s.method, .headers = headers, .read_body = rq->read_body, .body_ctx = rq->body_ctx,
        .body_size = rq->body_size, .buf = rq->buf, .buf_size = rq->buf_size,
        .on_body = rq->answer && rq->answer_size ? keep : NULL, .ctx = &a, .any_status = true,
    };
    const bool answered = bl_http_fetch(rq->open_io, rq->io_ctx, &h, out);
    wipe(headers, sizeof(headers));
    return answered;
}
