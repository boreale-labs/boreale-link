// bl_http — one HTTP/1.0 exchange over a byte stream (BlIo): plain TCP, or TLS
// through the console's ssl service (bl_tls). Just what the agent needs: a
// GET, or a request with headers of its own and a body read in pieces (from
// the card, say), the status, the Location of a redirect, the Date, and the
// answer's body handed over in pieces as it arrives (nothing is kept, so a
// page or an upload of any size fits a sysmodule's heap). HTTP/1.0 so that no server answers in chunks,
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
#define BL_HTTP_DATE_MAX     40     // the Date header kept (an IMF-fixdate is 29 characters)

typedef struct {
    int    status;                          // 200, 302…; 0 when no answer
    char   location[BL_HTTP_LOCATION_MAX];  // "" when there is none (or too long)
    char   etag[BL_HTTP_ETAG_MAX];          // the ETag header, "" when there is none (or too long)
    char   date[BL_HTTP_DATE_MAX];          // the Date header, "" when there is none (or too long)
    size_t body_bytes;                      // handed over
    int    attempts;                        // connections opened (1 without a retry)
    char   error[96];                       // English, "" when the exchange went through
} BlHttpResult;

// Fills `buf` with the next bytes of a request's body, at most `len`; returns
// how many, 0 or less when there is none left or it cannot be read.
typedef long (*BlHttpRead)(void *ctx, void *buf, size_t len);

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

    // What follows is for requests other than a plain GET; all zero is a GET.
    const char *method;           // NULL: "GET"
    const char *authority;        // the Host header ("host", or "host:port"); NULL: host
    const char *headers;          // more header lines, each ended by CRLF; NULL: none
    BlHttpRead  read_body;        // NULL: no body. Sends Content-Length: body_size
    void       *body_ctx;
    uint64_t    body_size;        // exactly what read_body gives in all
    // Where the request's head is written and the body passes through: needed
    // for a body, and for headers that do not fit 512 bytes. The body goes in
    // pieces of at most this size. Wiped before the function returns.
    char       *buf;
    size_t      buf_size;
    bool        any_status;       // on_body gets the answer's body whatever its status, not only a 200
} BlHttpReq;

// `open_io` is called once per attempt (a connection that was closed cannot be
// reused; a request with a body is never tried again, `retries` or not): it returns the stream to use, for example `bl_tls_io(&tls, NULL)`
// after clearing `tls`. Returns true when a status line was read.
typedef BlIo (*BlHttpIoFn)(void *ctx);
bool bl_http_fetch(BlHttpIoFn open_io, void *io_ctx, const BlHttpReq *req, BlHttpResult *out);

#ifdef __cplusplus
}
#endif
