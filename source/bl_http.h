// bl_http — one HTTP/1.0 GET over a byte stream (BlIo): plain TCP, or TLS
// through the console's ssl service (bl_tls). Just what the agent's
// checks need: the status, the Location of a redirect, and the body handed
// over in pieces as it arrives (nothing is kept, so a page of any size
// fits a sysmodule's heap). HTTP/1.0 so that no server answers in chunks,
// and no Accept-Encoding so that none compresses. One thread.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "mqtt_client.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BL_HTTP_LOCATION_MAX 192
#define BL_HTTP_HEAD_MAX     16384  // the head of a response read; a longer one fails
#define BL_HTTP_ETAG_MAX     96     // an ETag kept (quotes and W/ included); a longer one is dropped

typedef struct {
    int    status;                          // 200, 302…; 0 when no answer
    char   location[BL_HTTP_LOCATION_MAX];  // "" when there is none (or too long)
    char   etag[BL_HTTP_ETAG_MAX];          // the ETag header, "" when there is none (or too long)
    size_t body_bytes;                      // handed over
    int    attempts;                        // connections opened (1 without a retry)
    char   error[96];                       // English, "" when the exchange went through
} BlHttpResult;

// Called with each piece of the body, in order. Return false to stop reading.
typedef bool (*BlHttpBody)(void *ctx, const char *data, size_t len);

// Opens `host:port` on `io`, asks `path`, reads the head and then the body
// (only when `on_body` is not NULL: a redirect's answer is in its head) until
// the stream closes or `max_body` bytes were handed over, then closes `io`.
// `timeout_ms` bounds each wait. Returns true when a status line was read.
bool bl_http_get(BlIo io, const char *host, uint16_t port, const char *path, const char *user_agent,
                 int timeout_ms, BlHttpBody on_body, void *ctx, size_t max_body, BlHttpResult *out);

// A request with the rules sphaira's network layer learned (milliseconds
// everywhere, no seconds mixed in):
//  - every wait is bounded: `timeout_ms` (10 000 when 0) for one wait,
//    `total_ms` (0: none) for the whole exchange, so a server that sends a
//    byte per wait cannot hold the thread;
//  - a connection that fails to open, or is lost before the head arrived, is
//    tried again on a new connection, `retries` more times, after
//    `retry_wait_ms` (3 000 when 0), through `sleep_ms` (NULL: no wait);
//    nothing is retried once a status line was read, and a body is never
//    handed twice;
//  - `if_none_match` (an ETag a previous answer gave, NULL for none) makes the
//    request conditional: a 304 says "unchanged" in its head, with no body.
typedef struct {
    const char *host;
    uint16_t    port;
    const char *path;
    const char *user_agent;       // NULL: "boreale-link"
    const char *if_none_match;    // NULL: unconditional
    int         timeout_ms;
    int         total_ms;
    int         retries;
    int         retry_wait_ms;
    void      (*sleep_ms)(int ms);
    BlHttpBody  on_body;          // NULL: the head only
    void       *ctx;
    size_t      max_body;         // 0: no bound
} BlHttpReq;

// `open_io` is called once per attempt (a connection that was closed cannot be
// reused): it returns the stream to use, for example `bl_tls_io(&tls, NULL)`
// after clearing `tls`. Returns true when a status line was read.
typedef BlIo (*BlHttpIoFn)(void *ctx);
bool bl_http_fetch(BlHttpIoFn open_io, void *io_ctx, const BlHttpReq *req, BlHttpResult *out);

#ifdef __cplusplus
}
#endif
