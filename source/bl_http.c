// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_http.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_net.h"
#include "bl_trace.h"

static void fail(BlHttpResult *out, const char *what, const char *detail)
{
    snprintf(out->error, sizeof(out->error), "%s%s%s", what, detail && *detail ? ": " : "", detail ? detail : "");
}

static bool starts_with_nocase(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
    return true;
}

// The head, read a line at a time as it arrives: GitHub's carries headers
// of several KB, and only the status and the Location matter.
#define HEAD_TOTAL_MAX BL_HTTP_HEAD_MAX

typedef struct {
    char   line[BL_HTTP_ETAG_MAX + BL_HTTP_LOCATION_MAX + 16];
    size_t len, total;
    bool   over, first;
    size_t body;   // Content-Length, 0 when not told
} Head;

// One whole line (without its line break). Returns 1 at the blank line that ends the head, -1 when it is not HTTP.
static int head_line(Head *h, BlHttpResult *out)
{
    if (h->first) {
        h->first = false;
        if (h->over || strncmp(h->line, "HTTP/1.", 7) != 0) return -1;
        const char *sp = strchr(h->line, ' ');
        out->status = sp ? atoi(sp + 1) : 0;
        if (out->status < 100 || out->status > 599) {
            out->status = 0;
            return -1;
        }
        return 0;
    }
    if (h->len == 0 && !h->over) return 1;
    if (!h->over && starts_with_nocase(h->line, "location:")) {
        const char *v = h->line + 9;
        while (*v == ' ' || *v == '\t') v++;
        snprintf(out->location, sizeof(out->location), "%s", v);
    }
    if (!h->over && starts_with_nocase(h->line, "date:")) {
        const char *v = h->line + 5;
        while (*v == ' ' || *v == '\t') v++;
        if (strlen(v) < sizeof(out->date)) snprintf(out->date, sizeof(out->date), "%s", v);
    }
    if (!h->over && starts_with_nocase(h->line, "content-length:")) h->body = (size_t)strtoul(h->line + 15, NULL, 10);
    if (!h->over && starts_with_nocase(h->line, "etag:")) {
        const char *v = h->line + 5;
        while (*v == ' ' || *v == '\t') v++;
        snprintf(out->etag, sizeof(out->etag), "%s", v);
        if (strlen(v) >= sizeof(out->etag)) out->etag[0] = '\0';   // cut: a wrong tag would match nothing, or worse
    }
    return 0;
}

// Feeds `len` bytes of the head; returns how many it took: all of them, or up to
// and with the blank line (then *state is 1), or *state -1.
static size_t head_feed(Head *h, const char *data, size_t len, BlHttpResult *out, int *state)
{
    *state = 0;
    for (size_t i = 0; i < len; i++) {
        if (++h->total > HEAD_TOTAL_MAX) {
            *state = -1;
            return i + 1;
        }
        if (data[i] == '\n') {
            if (h->len && h->line[h->len - 1] == '\r') h->len--;
            h->line[h->len] = '\0';
            const int r = head_line(h, out);
            h->len = 0;
            h->over = false;
            if (r) {
                *state = r;
                return i + 1;
            }
        } else if (h->len + 1 < sizeof(h->line)) {
            h->line[h->len++] = data[i];
        } else {
            h->over = true;
        }
    }
    return len;
}

// The wait for one read or write: the per-wait bound, cut to what is left of the whole.
static int wait_of(int timeout_ms, uint64_t deadline)
{
    if (!deadline) return timeout_ms;
    const uint64_t now = bl_now_ms();
    if (now >= deadline) return 0;
    const uint64_t left = deadline - now;
    return left < (uint64_t)timeout_ms ? (int)left : timeout_ms;
}

// Overwrites what held a token or a signature, in a way the compiler keeps.
static void wipe(void *p, size_t len)
{
    volatile char *v = (volatile char *)p;
    while (len--) *v++ = 0;
}

// The request's head, then its body read and sent in pieces through `buf`.
// Returns NULL, or what failed; *sending is set when it was the connection.
static const char *send_request(BlIo io, const BlHttpReq *rq, char *buf, size_t buf_size, int timeout_ms,
                                uint64_t deadline, bool *sending)
{
    *sending = false;
    char cond[BL_HTTP_ETAG_MAX + 32] = "";
    if (rq->if_none_match && *rq->if_none_match) snprintf(cond, sizeof(cond), "If-None-Match: %s\r\n", rq->if_none_match);
    char length[40] = "";
    if (rq->read_body) snprintf(length, sizeof(length), "Content-Length: %llu\r\n", (unsigned long long)rq->body_size);
    const int n = snprintf(buf, buf_size,
                           "%s %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\n%s%s%sConnection: close\r\n\r\n",
                           rq->method ? rq->method : "GET", rq->path, rq->authority ? rq->authority : rq->host,
                           rq->user_agent ? rq->user_agent : "boreale-link", cond, rq->headers ? rq->headers : "", length);
    if (n < 0 || (size_t)n >= buf_size) return "request too long";
    *sending = true;
    if (io.write(io.ctx, buf, (size_t)n, wait_of(timeout_ms, deadline)) != 0) return "cannot send the request";
    for (uint64_t left = rq->read_body ? rq->body_size : 0; left;) {
        const int wait = wait_of(timeout_ms, deadline);
        if (wait <= 0) return "took too long";
        const size_t want = left < buf_size ? (size_t)left : buf_size;
        const long got = rq->read_body(rq->body_ctx, buf, want);
        if (got <= 0 || (size_t)got > want) {
            *sending = false;
            return "cannot read the body";
        }
        if (io.write(io.ctx, buf, (size_t)got, wait) != 0) return "cannot send the body";
        left -= (uint64_t)got;
    }
    return NULL;
}

// One exchange. *retryable is set when it failed before any status line was
// read and the cause may be the connection (not a wrong answer).
static bool attempt(BlIo io, const BlHttpReq *rq, uint64_t deadline, bool *retryable, BlHttpResult *out)
{
    const char *host = rq->host, *path = rq->path;
    const uint16_t port = rq->port;
    BlHttpBody on_body = rq->on_body;
    void *ctx = rq->ctx;
    const size_t max_body = rq->max_body;
    const int timeout_ms = rq->timeout_ms > 0 ? rq->timeout_ms : 10000;
    *retryable = false;
    memset(out, 0, sizeof(*out));
    char err[96] = "";
    const uint64_t t0 = bl_now_ms();
    BL_TRACE(BL_LOG_DEBUG, "http", "%s %.64s:%u %.100s", rq->method ? rq->method : "GET", host, (unsigned)port, path);
    if (io.open(io.ctx, host, port, timeout_ms, err, sizeof(err)) != 0) {
        fail(out, "cannot connect", err);
        *retryable = true;
        BL_TRACE(BL_LOG_DEBUG, "http", "%.64s: cannot connect in %u ms (%.60s)", host, (unsigned)(bl_now_ms() - t0), err);
        return false;
    }
    char small[512];
    char *buf = rq->buf && rq->buf_size ? rq->buf : small;
    const size_t buf_size = rq->buf && rq->buf_size ? rq->buf_size : sizeof(small);
    bool sending;
    const char *unsent = send_request(io, rq, buf, buf_size, timeout_ms, deadline, &sending);
    wipe(buf, buf_size);   // it held the headers: a token among them
    // A server may answer before it has the whole body (too large, refused)
    // and close: what it said is still there to read.
    if (unsent && !(sending && rq->read_body)) {
        io.close(io.ctx);
        fail(out, unsent, NULL);
        *retryable = sending;
        return false;
    }
    if (unsent) BL_TRACE(BL_LOG_DEBUG, "http", "%.64s: %s, reading what the server says", host, unsent);

    Head head = { .first = true };
    bool got_head = false, stopped = false;
    for (;;) {
        char chunk[512];
        const int wait = wait_of(timeout_ms, deadline);
        if (wait <= 0) {
            fail(out, "took too long", NULL);
            break;
        }
        const long r = io.read(io.ctx, chunk, sizeof(chunk), wait);
        if (r < 0) {   // closed: the end of the body
            if (got_head && out->body_bytes < head.body) fail(out, "the answer was cut short", NULL);
            break;
        }
        if (r == 0) {
            fail(out, "no answer", NULL);
            break;
        }
        const char *data = chunk;
        size_t len = (size_t)r;
        if (!got_head) {
            int state;
            const size_t took = head_feed(&head, data, len, out, &state);
            if (state < 0) {
                fail(out, head.total > HEAD_TOTAL_MAX ? "the answer's head is too long" : "not an HTTP answer", NULL);
                break;
            }
            if (state == 0) continue;
            got_head = true;
            BL_TRACE(BL_LOG_VERBOSE, "http", "head: status %d%s%.80s, %u ms", out->status, out->location[0] ? ", location " : "",
                     out->location, (unsigned)(bl_now_ms() - t0));
            data += took;
            len -= took;
            if (!on_body || (out->status != 200 && !rq->any_status)) break;   // a redirect or an error: the head says it
        }
        if (len && on_body) {
            if (max_body && out->body_bytes + len > max_body) len = max_body - out->body_bytes;
            if (len && !on_body(ctx, data, len)) stopped = true;
            out->body_bytes += len;
            if (stopped || (max_body && out->body_bytes >= max_body)) break;
        }
    }
    io.close(io.ctx);
    if (!got_head && unsent) fail(out, unsent, NULL);
    if (!got_head && !out->error[0]) fail(out, "no answer", NULL);
    // Lost or silent before a status line: the connection, not the server's word.
    if (!got_head && head.first && !rq->read_body) *retryable = true;
    BL_TRACE(BL_LOG_VERBOSE, "http", "%.64s%.100s: %s, status %d, %u B of body, %u ms%s%.60s", host, path,
             got_head ? "done" : "no head", out->status, (unsigned)out->body_bytes, (unsigned)(bl_now_ms() - t0),
             out->error[0] ? ", " : "", out->error);
    return got_head;
}

bool bl_http_fetch(BlHttpIoFn open_io, void *io_ctx, const BlHttpReq *req, BlHttpResult *out)
{
    const int retries = req->retries > 0 && !req->read_body ? req->retries : 0;
    const int retry_wait = req->retry_wait_ms > 0 ? req->retry_wait_ms : 3000;
    const uint64_t deadline = req->total_ms > 0 ? bl_now_ms() + (uint64_t)req->total_ms : 0;
    BlHttpResult last;
    bool got = false;
    int tries = 0;
    for (;;) {
        bool retryable;
        tries++;
        got = attempt(open_io(io_ctx), req, deadline, &retryable, out);
        out->attempts = tries;
        if (got || !retryable || tries > retries) break;
        if (deadline && bl_now_ms() + (uint64_t)retry_wait >= deadline) {
            BL_TRACE(BL_LOG_DEBUG, "http", "%.64s: no time left for a retry (%u ms in all)", req->host, (unsigned)req->total_ms);
            break;
        }
        last = *out;
        BL_TRACE(BL_LOG_WARN, "http", "%.64s%.100s: %.80s, new connection in %d ms (%d of %d)", req->host, req->path,
                 last.error, retry_wait, tries, retries);
        if (req->sleep_ms) req->sleep_ms(retry_wait);
    }
    if (tries > 1)
        BL_TRACE(got ? BL_LOG_INFO : BL_LOG_WARN, "http", "%.64s%.100s: %s after %d connections", req->host, req->path,
                 got ? "answered" : "gave up", tries);
    return got;
}

bool bl_http_get(BlIo io, const char *host, uint16_t port, const char *path, const char *user_agent,
                 int timeout_ms, BlHttpBody on_body, void *ctx, size_t max_body, BlHttpResult *out)
{
    const BlHttpReq rq = { .host = host, .port = port, .path = path, .user_agent = user_agent, .timeout_ms = timeout_ms,
                           .on_body = on_body, .ctx = ctx, .max_body = max_body };
    bool retryable;
    const bool got = attempt(io, &rq, 0, &retryable, out);
    out->attempts = 1;
    return got;
}
