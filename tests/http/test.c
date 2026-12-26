// bl_http: a GET over a scripted stream: the head read a line at a time (a
// head of several KB, split anywhere), a redirect's Location, a body handed
// over in pieces, and each way the exchange fails.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bl_http.h"
#include "check.h"

typedef struct {
    const char *answer;     // what the "server" says
    size_t      answer_len;
    size_t      piece;      // bytes handed per read
    size_t      at;
    bool        refuse;     // open fails
    bool        silent;     // reads time out
    char        sent[512];
    bool        closed;
    int         opens;       // connections opened
    int         fail_opens;  // the first N opens fail
    int         drop_conns;  // the first N connections are cut before any answer
    int         read_ms;     // each read takes this long
} Fake;

static int f_open(void *ctx, const char *host, uint16_t port, int t, char *err, size_t n)
{
    Fake *f = ctx;
    (void)host; (void)port; (void)t;
    f->opens++;
    f->at = 0;
    f->closed = false;
    if (f->opens <= f->fail_opens) {
        snprintf(err, n, "reset");
        return -1;
    }
    if (f->refuse) {
        snprintf(err, n, "refused");
        return -1;
    }
    return 0;
}
static int f_write(void *ctx, const void *buf, size_t len, int t)
{
    Fake *f = ctx;
    (void)t;
    snprintf(f->sent, sizeof(f->sent), "%.*s", (int)len, (const char *)buf);
    return 0;
}
static long f_read(void *ctx, void *buf, size_t len, int t)
{
    Fake *f = ctx;
    (void)t;
    if (f->read_ms) usleep((useconds_t)f->read_ms * 1000);
    if (f->silent) return 0;
    if (f->opens <= f->drop_conns) return -1;
    if (f->at >= f->answer_len) return -1;
    size_t n = f->answer_len - f->at;
    if (n > f->piece) n = f->piece;
    if (n > len) n = len;
    memcpy(buf, f->answer + f->at, n);
    f->at += n;
    return (long)n;
}
static void f_close(void *ctx) { ((Fake *)ctx)->closed = true; }

static BlIo io_of(Fake *f)
{
    BlIo io = { f, f_open, f_write, f_read, f_close };
    return io;
}

typedef struct { char text[1024]; size_t len; size_t calls; size_t stop_after; } Body;

static bool on_body(void *ctx, const char *data, size_t len)
{
    Body *b = ctx;
    if (b->len + len < sizeof(b->text)) memcpy(b->text + b->len, data, len);
    b->len += len;
    b->calls++;
    return !b->stop_after || b->len < b->stop_after;
}

static void test_redirect(void)
{
    // GitHub's head: many headers, the Location in the middle, over 2 KB.
    char big[4096];
    size_t n = 0;
    const char *first = "HTTP/1.1 302 Found\r\nServer: GitHub.com\r\nContent-Security-Policy: ";
    const char *last = "\r\nlocation: https://github.com/CTCaer/hekate/releases/tag/v6.5.4\r\nContent-Length: 0\r\n\r\n";
    memcpy(big, first, strlen(first));
    n = strlen(first);
    for (int i = 0; i < 200; i++) {
        char word[16];
        const size_t w = (size_t)snprintf(word, sizeof(word), "x-%d ", i);   // at most 6 bytes
        REQUIRE(w < sizeof(word) && n + w + strlen(last) < sizeof(big));
        memcpy(big + n, word, w);
        n += w;
    }
    memcpy(big + n, last, strlen(last));
    n += strlen(last);
    for (size_t piece = 1; piece <= 600; piece += (piece < 10 ? 1 : 197)) {
        Fake f = { big, n, piece, 0, false, false, "", false, 0, 0, 0, 0 };
        BlHttpResult r;
        CHECK(bl_http_get(io_of(&f), "github.com", 443, "/CTCaer/hekate/releases/latest", "boreale-link/1", 5000, NULL,
                          NULL, 0, &r));
        CHECK(r.status == 302 && !strcmp(r.location, "https://github.com/CTCaer/hekate/releases/tag/v6.5.4"));
        CHECK(f.closed && strstr(f.sent, "GET /CTCaer/hekate/releases/latest HTTP/1.0\r\nHost: github.com\r\n"));
        CHECK(strstr(f.sent, "User-Agent: boreale-link/1\r\n") && !strstr(f.sent, "Accept-Encoding"));
    }
}

// Closed before the length it told: said, whatever was read.
static void test_body_cut(void)
{
    const char *a = "HTTP/1.0 200 OK\r\nContent-Length: 20\r\n\r\n0123456789";
    Fake f = { a, strlen(a), 80, 0, false, false, "", false, 0, 0, 0, 0 };
    Body b = { "", 0, 0, 0 };
    BlHttpResult r;
    CHECK(bl_http_get(io_of(&f), "x.org", 443, "/", NULL, 5000, on_body, &b, 0, &r) && r.body_bytes == 10 && r.error[0]);
    const char *whole = "HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\n0123456789";
    Fake g = { whole, strlen(whole), 80, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(bl_http_get(io_of(&g), "x.org", 443, "/", NULL, 5000, on_body, &b, 0, &r) && r.body_bytes == 10 && !r.error[0]);
}

static void test_body(void)
{
    const char *a = "HTTP/1.0 200 OK\r\nContent-Type: text/plain\r\n\r\nline one\n| [[23.0.1]]\n";
    for (size_t piece = 1; piece <= 80; piece += 13) {
        Fake f = { a, strlen(a), piece, 0, false, false, "", false, 0, 0, 0, 0 };
        Body b = { "", 0, 0, 0 };
        BlHttpResult r;
        CHECK(bl_http_get(io_of(&f), "x.org", 443, "/", NULL, 5000, on_body, &b, 0, &r));
        CHECK(r.status == 200 && r.body_bytes == strlen("line one\n| [[23.0.1]]\n") && b.len == r.body_bytes);
        CHECK(!strncmp(b.text, "line one\n| [[23.0.1]]\n", b.len));
    }
    // A bound on the body, and a caller that stops.
    Fake f = { a, strlen(a), 10, 0, false, false, "", false, 0, 0, 0, 0 };
    Body b = { "", 0, 0, 0 };
    BlHttpResult r;
    CHECK(bl_http_get(io_of(&f), "x.org", 443, "/", NULL, 5000, on_body, &b, 5, &r) && r.body_bytes == 5 && b.len == 5);
    Fake g = { a, strlen(a), 10, 0, false, false, "", false, 0, 0, 0, 0 };
    Body c = { "", 0, 0, 4 };
    CHECK(bl_http_get(io_of(&g), "x.org", 443, "/", NULL, 5000, on_body, &c, 0, &r) && c.len >= 4 && g.closed);
}

static BlIo io_fn(void *ctx) { return io_of(ctx); }
static int g_slept, g_sleeps;
static void fake_sleep(int ms) { g_slept += ms; g_sleeps++; }

static BlHttpReq req_of(void)
{
    BlHttpReq r = { .host = "x.org", .port = 443, .path = "/", .timeout_ms = 100 };
    return r;
}

static void test_retry(void)
{
    const char *ok = "HTTP/1.1 200 OK\r\nETag: \"abc\"\r\n\r\nbody";
    BlHttpResult r;
    BlHttpReq q = req_of();
    q.retries = 1;
    q.sleep_ms = fake_sleep;

    // A connect that fails once is tried again after 3 s (the default wait).
    g_slept = g_sleeps = 0;
    Fake a = { ok, strlen(ok), 8, 0, false, false, "", false, 0, 1, 0, 0 };
    CHECK(bl_http_fetch(io_fn, &a, &q, &r) && r.status == 200 && r.attempts == 2 && a.opens == 2);
    CHECK(g_sleeps == 1 && g_slept == 3000 && !strcmp(r.etag, "\"abc\""));

    // A connection lost before the head is replaced, and the body arrives once.
    Fake b = { ok, strlen(ok), 8, 0, false, false, "", false, 0, 0, 1, 0 };
    Body body = { "", 0, 0, 0 };
    q.on_body = on_body;
    q.ctx = &body;
    CHECK(bl_http_fetch(io_fn, &b, &q, &r) && r.attempts == 2 && body.len == 4 && !strncmp(body.text, "body", 4));
    q.on_body = NULL;

    // Retries are bounded: two failures with one retry gives up.
    Fake c = { ok, strlen(ok), 8, 0, false, false, "", false, 0, 2, 0, 0 };
    CHECK(!bl_http_fetch(io_fn, &c, &q, &r) && r.attempts == 2 && c.opens == 2 && strstr(r.error, "reset"));

    // No retries by default.
    Fake d = { ok, strlen(ok), 8, 0, false, false, "", false, 0, 1, 0, 0 };
    BlHttpReq p = req_of();
    CHECK(!bl_http_fetch(io_fn, &d, &p, &r) && r.attempts == 1 && d.opens == 1);

    // A wrong answer is not the connection's fault: no retry.
    const char *junk = "<html>nope\r\n\r\n";
    Fake e = { junk, strlen(junk), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_fetch(io_fn, &e, &q, &r) && r.attempts == 1 && e.opens == 1);

    // Nothing is retried once a status line was read (a 500 is an answer).
    const char *bad = "HTTP/1.1 500 Oops\r\n\r\n";
    Fake f = { bad, strlen(bad), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(bl_http_fetch(io_fn, &f, &q, &r) && r.status == 500 && r.attempts == 1);
}

static void test_conditional(void)
{
    const char *nm = "HTTP/1.1 304 Not Modified\r\nETag: W/\"v2\"\r\n\r\n";
    BlHttpResult r;
    BlHttpReq q = req_of();
    q.if_none_match = "W/\"v2\"";
    Body b = { "", 0, 0, 0 };
    q.on_body = on_body;
    q.ctx = &b;
    Fake f = { nm, strlen(nm), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(bl_http_fetch(io_fn, &f, &q, &r) && r.status == 304 && b.len == 0 && !strcmp(r.etag, "W/\"v2\""));
    CHECK(strstr(f.sent, "If-None-Match: W/\"v2\"\r\n"));

    // Without a tag the header is not sent; a tag too long for the field is dropped.
    char longtag[300] = "HTTP/1.1 200 OK\r\nETag: \"";
    memset(longtag + strlen(longtag), 'e', 200);
    strcpy(longtag + strlen(longtag), "\"\r\n\r\n");
    Fake g = { longtag, strlen(longtag), 50, 0, false, false, "", false, 0, 0, 0, 0 };
    BlHttpReq p = req_of();
    CHECK(bl_http_fetch(io_fn, &g, &p, &r) && r.status == 200 && !r.etag[0] && !strstr(g.sent, "If-None-Match"));
}

static void test_total(void)
{
    // A server that sends a byte per wait never trips the per-wait bound; the whole-exchange bound cuts it.
    BlHttpResult r;
    BlHttpReq q = req_of();
    q.timeout_ms = 1000;
    q.total_ms = 120;
    q.on_body = NULL;
    char slow[8192];
    memcpy(slow, "HTTP/1.1 200 OK\r\n", 17);
    memset(slow + 17, 'z', sizeof(slow) - 17);
    Fake f = { slow, sizeof(slow), 1, 0, false, false, "", false, 0, 0, 0, 25 };
    CHECK(!bl_http_fetch(io_fn, &f, &q, &r) && strstr(r.error, "took too long") && f.closed && f.at < 20);
    // The wait before a retry does not outlast the bound.
    Fake g = { slow, sizeof(slow), 1, 0, false, false, "", false, 0, 5, 0, 0 };
    q.retries = 3;
    q.retry_wait_ms = 500;
    q.sleep_ms = fake_sleep;
    g_slept = g_sleeps = 0;
    CHECK(!bl_http_fetch(io_fn, &g, &q, &r) && g.opens == 1 && g_sleeps == 0);
}

static void test_errors(void)
{
    BlHttpResult r;
    Fake refuse = { "", 0, 10, 0, true, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&refuse), "x.org", 443, "/", NULL, 100, NULL, NULL, 0, &r) && strstr(r.error, "refused") && r.status == 0);

    Fake silent = { "", 0, 10, 0, false, true, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&silent), "x.org", 443, "/", NULL, 100, NULL, NULL, 0, &r) && r.error[0] && silent.closed);

    const char *junk = "<html>not http at all\r\n\r\n";
    Fake j = { junk, strlen(junk), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&j), "x.org", 443, "/", NULL, 100, NULL, NULL, 0, &r) && r.status == 0 && r.error[0]);

    const char *cut = "HTTP/1.1 200 OK\r\nServer: x\r\n";   // closed before the blank line
    Fake c = { cut, strlen(cut), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&c), "x.org", 443, "/", NULL, 100, NULL, NULL, 0, &r) && r.error[0]);

    const char *nf = "HTTP/1.1 404 Not Found\r\n\r\nbody";
    Fake n = { nf, strlen(nf), 8, 0, false, false, "", false, 0, 0, 0, 0 };
    Body b = { "", 0, 0, 0 };
    CHECK(bl_http_get(io_of(&n), "x.org", 443, "/", NULL, 100, on_body, &b, 0, &r) && r.status == 404 && b.len == 0);

    // A head that never ends is cut off.
    char *endless = malloc(40000);
    memset(endless, 'a', 40000);
    memcpy(endless, "HTTP/1.1 200 OK\r\n", 17);
    Fake e = { endless, 40000, 500, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&e), "x.org", 443, "/", NULL, 100, NULL, NULL, 0, &r) && r.error[0]);
    free(endless);

    // A path too long for the request.
    char path[600];
    memset(path, 'p', sizeof(path));
    path[0] = '/';
    path[sizeof(path) - 1] = '\0';
    Fake l = { "", 0, 10, 0, false, false, "", false, 0, 0, 0, 0 };
    CHECK(!bl_http_get(io_of(&l), "x.org", 443, path, NULL, 100, NULL, NULL, 0, &r) && l.closed);
}

int main(void)
{
    test_redirect();
    test_body();
    test_body_cut();
    test_errors();
    test_retry();
    test_conditional();
    test_total();
    return CHECK_DONE("http: head, redirect, body and failures assertions passed");
}
