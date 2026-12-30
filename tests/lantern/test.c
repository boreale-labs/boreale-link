// lantern_request (and bl_sign, bl_http under it): Lantern's signature vectors
// byte for byte, then a POST over a scripted stream: the body in pieces, an
// answer before the end of it, and what is never sent.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "lantern_request.h"
#include "../../third_party/monocypher/monocypher-ed25519.h"
#include "check.h"
#include "sha256.h"
#include "vectors.h"

typedef struct {
    char        sent[65536];
    size_t      len, biggest;   // bytes written, the largest write after the head
    int         writes, opens;
    int         cut_after;      // writes accepted before the server stops reading; 0: all
    const char *answer;
    size_t      at;
    char        host[128];
    uint16_t    port;
} Fake;

static int f_open(void *ctx, const char *host, uint16_t port, int t, char *err, size_t n)
{
    Fake *f = ctx;
    (void)t; (void)err; (void)n;
    f->opens++;
    f->port = port;
    snprintf(f->host, sizeof(f->host), "%s", host);
    return 0;
}
static int f_write(void *ctx, const void *buf, size_t len, int t)
{
    Fake *f = ctx;
    (void)t;
    if (f->cut_after && f->writes >= f->cut_after) return -1;
    if (f->writes++ && len > f->biggest) f->biggest = len;
    REQUIRE(f->len + len < sizeof(f->sent));
    memcpy(f->sent + f->len, buf, len);
    f->len += len;
    f->sent[f->len] = '\0';
    return 0;
}
static long f_read(void *ctx, void *buf, size_t len, int t)
{
    Fake *f = ctx;
    (void)t;
    const size_t left = f->answer ? strlen(f->answer) - f->at : 0;
    if (!left) return -1;
    const size_t n = left < len ? left : len;
    memcpy(buf, f->answer + f->at, n);
    f->at += n;
    return (long)n;
}
static void f_close(void *ctx) { (void)ctx; }
static BlIo open_fake(void *ctx)
{
    BlIo io = { ctx, f_open, f_write, f_read, f_close };
    return io;
}

static void digest_of(const char *body, uint8_t out[32]) { test_sha256(out, body, strlen(body)); }

static void test_vectors(const LanternKey *key)
{
    CHECK(!strcmp(key->keyid, VEC_KEYID));
    for (size_t i = 0; i < sizeof(VECTORS) / sizeof(VECTORS[0]); i++) {
        uint8_t digest[32];
        digest_of(VECTORS[i].body, digest);
        char nonce[BL_SIGN_NONCE_MAX] = "", scratch[LANTERN_SCRATCH_SIZE], want[1280];
        const char *at = strstr(VECTORS[i].input, "nonce=\"");
        REQUIRE(at && sscanf(at + 7, "%64[^\"]", nonce) == 1);
        // Through the module's own signer: what goes on the wire is compared.
        char path[256];
        const char *slash = strchr(VECTORS[i].uri + 8, '/');
        REQUIRE(slash != NULL);
        snprintf(path, sizeof(path), "%s", slash);
        BlUrl url;
        char origin[256];
        snprintf(origin, sizeof(origin), "%.*s", (int)(slash - VECTORS[i].uri), VECTORS[i].uri);
        REQUIRE(bl_url_split(origin, &url));

        const bool body = VECTORS[i].body[0] != '\0';
        // lantern_request makes a nonce of 16 bytes (22 characters) and sends no DELETE: test_base has the others.
        if (!strcmp(VECTORS[i].method, "DELETE") || strlen(nonce) != 22) continue;
        static Fake f;
        memset(&f, 0, sizeof(f));
        f.answer = "HTTP/1.0 200 OK\r\n\r\n";
        char buf[LANTERN_BUF_SIZE];
        FILE *file = tmpfile();
        REQUIRE(file != NULL);
        fputs(VECTORS[i].body, file);
        rewind(file);
        LanternRequest rq = {
            .open_io = open_fake, .io_ctx = &f, .url = &url, .path = path,
            .token = VECTORS[i].authorization ? VEC_TOKEN : NULL, .key = key, .created = VEC_TIME,
            .read_body = body ? lantern_read_file : NULL, .body_ctx = file, .body_size = strlen(VECTORS[i].body),
            .body_sha256 = body ? digest : NULL, .buf = buf, .buf_size = sizeof(buf),
            .scratch = scratch, .scratch_size = sizeof(scratch),
        };
        // The vectors' nonce is given as text: the 16 bytes behind it.
        uint8_t raw[18] = {0};
        unsigned bits = 0, have = 0;
        size_t n = 0;
        for (const char *c = nonce; *c && n < sizeof(raw); c++) {
            const int v = *c >= 'A' && *c <= 'Z' ? *c - 'A' : *c >= 'a' && *c <= 'z' ? *c - 'a' + 26
                          : *c >= '0' && *c <= '9' ? *c - '0' + 52 : *c == '-' ? 62 : 63;
            bits = bits << 6 | (unsigned)v;
            if ((have += 6) >= 8) raw[n++] = (uint8_t)(bits >> (have -= 8));
        }
        memcpy(rq.nonce, raw, sizeof(rq.nonce));
        BlHttpResult r;
        CHECK(lantern_request(&rq, &r) && r.status == 200);
        fclose(file);

        const char *lines[][2] = { { "Authorization", VECTORS[i].authorization }, { "Content-Digest", VECTORS[i].digest },
                                   { "Signature-Input", VECTORS[i].input }, { "Signature", VECTORS[i].signature } };
        for (size_t l = 0; l < 4; l++) {
            if (!lines[l][1]) continue;
            snprintf(want, sizeof(want), "\r\n%s: %s\r\n", lines[l][0], lines[l][1]);
            if (!CHECK(strstr(f.sent, want) != NULL)) fprintf(stderr, "  vector \"%s\", %s\n", VECTORS[i].name, lines[l][0]);
        }
        snprintf(want, sizeof(want), "%s %s HTTP/1.0\r\nHost: %s\r\n", VECTORS[i].method, path, url.authority);
        CHECK(strstr(f.sent, want) == f.sent);
    }
}

// Every vector's signature base, the DELETE's included, on bl_sign alone.
typedef struct {
    const LanternKey *key;
    char              base[1024];
} Signer;

static void spy(void *ctx, const uint8_t *msg, size_t len, uint8_t sig[64])
{
    Signer *s = ctx;
    snprintf(s->base, sizeof(s->base), "%.*s", (int)len, (const char *)msg);
    crypto_ed25519_sign(sig, s->key->secret, msg, len);
}

static void test_base(const LanternKey *key)
{
    for (size_t i = 0; i < sizeof(VECTORS) / sizeof(VECTORS[0]); i++) {
        uint8_t digest[32];
        digest_of(VECTORS[i].body, digest);
        char nonce[BL_SIGN_NONCE_MAX] = "", scratch[LANTERN_SCRATCH_SIZE], headers[1280];
        REQUIRE(sscanf(strstr(VECTORS[i].input, "nonce=\"") + 7, "%64[^\"]", nonce) == 1);
        Signer signer = { .key = key };
        const BlSignReq s = { .method = VECTORS[i].method, .target_uri = VECTORS[i].uri,
                              .token = VECTORS[i].authorization ? VEC_TOKEN : NULL,
                              .body_sha256 = VECTORS[i].body[0] ? digest : NULL, .sign = spy, .sign_ctx = &signer,
                              .keyid = VEC_KEYID, .nonce = nonce, .created = VEC_TIME };
        CHECK(bl_sign_headers(&s, scratch, sizeof(scratch), headers, sizeof(headers)) > 0);
        if (!CHECK(!strcmp(signer.base, VECTORS[i].base))) fprintf(stderr, "  vector \"%s\"\n", VECTORS[i].name);
        char want[512];
        snprintf(want, sizeof(want), "Signature-Input: %s\r\nSignature: %s\r\n", VECTORS[i].input, VECTORS[i].signature);
        CHECK(strstr(headers, want) != NULL);
        for (size_t c = 0; c < sizeof(scratch); c++) REQUIRE(scratch[c] == 0);
    }
    char scratch[LANTERN_SCRATCH_SIZE], headers[64];
    BlSignReq s = { .method = "GET", .target_uri = "https://shelf.example.org/", .token = "et_a\r\nX: y" };
    CHECK(!bl_sign_headers(&s, scratch, sizeof(scratch), headers, sizeof(headers)) && !headers[0]);
    s.token = VEC_TOKEN;   // a room too small: nothing, not half a header
    CHECK(!bl_sign_headers(&s, scratch, sizeof(scratch), headers, 20) && !headers[0]);
}

static void test_url_and_date(void)
{
    BlUrl u;
    CHECK(bl_url_split("https://Shelf.Example.org", &u) && u.tls && u.port == 443 && !strcmp(u.authority, "shelf.example.org") &&
          !u.prefix[0]);
    CHECK(bl_url_split("http://192.0.2.10:8465/", &u) && !u.tls && u.port == 8465 && !strcmp(u.authority, "192.0.2.10:8465"));
    CHECK(bl_url_split("https://[2001:DB8::1]:443/shelf/", &u) && !strcmp(u.host, "2001:db8::1") &&
          !strcmp(u.authority, "[2001:db8::1]") && !strcmp(u.prefix, "/shelf"));
    const char *bad[] = { "", "ftp://a", "https://", "https://me@a.example.org", "https://a.example.org:0",
                          "https://a.example.org:70000", "https://a b", "https://a.example.org/?q=1", "https://[::1" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        if (!CHECK(!bl_url_split(bad[i], &u))) fprintf(stderr, "  %s\n", bad[i]);
    CHECK(bl_http_date("Thu, 01 Jan 1970 00:00:00 GMT") == 0);
    CHECK(bl_http_date("Sun, 06 Nov 1994 08:49:37 GMT") == 784111777);
    CHECK(bl_http_date("Tue, 29 Feb 2028 23:59:59 GMT") == 1835481599);
    CHECK(bl_http_date("yesterday") == -1 && bl_http_date("Sun, 06 Nov 1994 08:49:37") == -1 && bl_http_date("") == -1);
}

// A body larger than the buffer, from a file: the backup's POST.
static void test_upload(const LanternKey *key)
{
    static char body[40000];
    for (size_t i = 0; i < sizeof(body); i++) body[i] = (char)('a' + i % 26);
    uint8_t digest[32];
    test_sha256(digest, body, sizeof(body));
    BlUrl url;
    REQUIRE(bl_url_split("https://shelf.example.org:8443", &url));
    static Fake f;
    static char buf[LANTERN_BUF_SIZE];
    char scratch[LANTERN_SCRATCH_SIZE], answer[64];
    FILE *file = tmpfile();
    REQUIRE(file && fwrite(body, 1, sizeof(body), file) == sizeof(body));
    LanternRequest rq = {
        .open_io = open_fake, .io_ctx = &f, .url = &url, .path = "/api/lantern/v1/app-backups/playguard", .token = VEC_TOKEN,
        .key = key, .created = VEC_TIME, .headers = "Lantern-Platform: switch\r\n", .read_body = lantern_read_file,
        .body_ctx = file, .body_size = sizeof(body), .body_sha256 = digest, .buf = buf, .buf_size = sizeof(buf),
        .scratch = scratch, .scratch_size = sizeof(scratch), .answer = answer, .answer_size = sizeof(answer),
    };
    BlHttpResult r;

    rewind(file);
    memset(&f, 0, sizeof(f));
    f.answer = "HTTP/1.1 201 Created\r\nDate: Sun, 06 Nov 1994 08:49:37 GMT\r\nContent-Length: 17\r\n\r\n{\"backup_id\":\"b\"}";
    CHECK(lantern_request(&rq, &r) && r.status == 201 && !strcmp(answer, "{\"backup_id\":\"b\"}"));
    CHECK(!strcmp(r.date, "Sun, 06 Nov 1994 08:49:37 GMT") && !strcmp(f.host, "shelf.example.org") && f.port == 8443);
    const char *start = strstr(f.sent, "\r\n\r\n");
    CHECK(start && f.len - (size_t)(start + 4 - f.sent) == sizeof(body) && !memcmp(start + 4, body, sizeof(body)));
    CHECK(strstr(f.sent, "Content-Length: 40000\r\n") && strstr(f.sent, "Lantern-Platform: switch\r\n"));
    CHECK(f.biggest <= sizeof(buf) && f.writes >= 4);
    for (size_t c = 0; c < sizeof(buf); c++) REQUIRE(buf[c] == 0);

    // Refused before the end of it: the answer is read, an error's body included.
    rewind(file);
    memset(&f, 0, sizeof(f));
    f.cut_after = 2;
    f.answer = "HTTP/1.0 413 Content Too Large\r\n\r\n{\"code\":\"too_large\"}";
    CHECK(lantern_request(&rq, &r) && r.status == 413 && !strcmp(answer, "{\"code\":\"too_large\"}"));

    // Cut with no answer: it fails, and is not tried again.
    rewind(file);
    memset(&f, 0, sizeof(f));
    f.cut_after = 2;
    CHECK(!lantern_request(&rq, &r) && r.status == 0 && !strcmp(r.error, "cannot send the body") && f.opens == 1);

    // A file shorter than said.
    rewind(file);
    memset(&f, 0, sizeof(f));
    f.answer = "HTTP/1.0 201 Created\r\n\r\n";
    rq.body_size = sizeof(body) + 10;
    CHECK(!lantern_request(&rq, &r) && !strcmp(r.error, "cannot read the body"));
    rq.body_size = sizeof(body);

    // A pinned key cannot be checked: nothing is opened.
    memset(&f, 0, sizeof(f));
    rq.pinned = true;
    CHECK(!lantern_request(&rq, &r) && f.opens == 0 && f.len == 0);
    rq.pinned = false;

    // A bearer-only access signs nothing.
    rewind(file);
    memset(&f, 0, sizeof(f));
    f.answer = "HTTP/1.0 201 Created\r\n\r\n";
    rq.key = NULL;
    CHECK(lantern_request(&rq, &r) && strstr(f.sent, "Authorization: Bearer ") && !strstr(f.sent, "Signature"));
    fclose(file);
}

int main(void)
{
    LanternKey key;
    REQUIRE(lantern_key_of_seed(&key, VEC_SEED, test_sha256));
    LanternKey no;
    CHECK(!lantern_key_of_seed(&no, "12", test_sha256) && !lantern_key_of_seed(&no, NULL, test_sha256));
    test_url_and_date();
    test_base(&key);
    test_vectors(&key);
    test_upload(&key);
    lantern_key_wipe(&key);
    CHECK(!key.keyid[0]);
    return CHECK_DONE("lantern: signature vectors and requests passed");
}
