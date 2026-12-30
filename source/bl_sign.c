// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_sign.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }

bool bl_url_split(const char *url, BlUrl *out)
{
    memset(out, 0, sizeof(*out));
    if (!url) return false;
    const char *p;
    if (!strncmp(url, "https://", 8)) {
        out->tls = true;
        p = url + 8;
    } else if (!strncmp(url, "http://", 7)) {
        p = url + 7;
    } else {
        return false;
    }
    for (const char *c = p; *c; c++)
        if ((unsigned char)*c <= ' ' || *c == 0x7F) return false;
    const bool v6 = *p == '[';
    const char *host = v6 ? p + 1 : p;
    const char *end = v6 ? strchr(host, ']') : host + strcspn(host, ":/?#");
    if (!end) return false;
    const size_t n = (size_t)(end - host);
    if (!n || n >= sizeof(out->host)) return false;
    for (size_t i = 0; i < n; i++) {
        if (host[i] == '@' || host[i] == '/') return false;
        out->host[i] = lower(host[i]);
    }
    if (v6) end++;
    const uint16_t scheme_port = out->tls ? 443 : 80;
    uint32_t port = scheme_port;
    if (*end == ':') {
        port = 0;
        const char *d = ++end;
        for (; *end >= '0' && *end <= '9' && port <= 65535; end++) port = port * 10 + (uint32_t)(*end - '0');
        if (end == d || !port || port > 65535) return false;
    }
    if (*end && *end != '/') return false;
    out->port = (uint16_t)port;
    size_t rest = strlen(end);
    while (rest && end[rest - 1] == '/') rest--;
    if (rest >= sizeof(out->prefix) || memchr(end, '?', rest) || memchr(end, '#', rest)) return false;
    memcpy(out->prefix, end, rest);
    int w = snprintf(out->authority, sizeof(out->authority), v6 ? "[%s]" : "%s", out->host);
    if (w > 0 && port != scheme_port) snprintf(out->authority + w, sizeof(out->authority) - (size_t)w, ":%u", (unsigned)port);
    return true;
}

// base64 of `len` bytes in `alphabet`'s last two characters, `pad` adding '='.
static size_t base64(const uint8_t *data, size_t len, const char *last, bool pad, char *out, size_t cap)
{
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    const size_t need = pad ? (len + 2) / 3 * 4 : (len * 4 + 2) / 3;
    if (need >= cap) return 0;
    size_t n = 0;
    for (size_t i = 0; i < len; i += 3) {
        const size_t left = len - i;
        const uint32_t v = (uint32_t)data[i] << 16 | (left > 1 ? (uint32_t)data[i + 1] << 8 : 0) | (left > 2 ? data[i + 2] : 0);
        for (int k = 0; k < 4; k++) {
            if ((size_t)k > left) {
                if (pad) out[n++] = '=';
                continue;
            }
            const unsigned six = v >> (18 - 6 * k) & 63;
            out[n++] = six < 62 ? A[six] : last[six - 62];
        }
    }
    out[n] = '\0';
    return n;
}

size_t bl_base64url(const uint8_t *data, size_t len, char *out, size_t cap)
{
    return base64(data, len, "-_", false, out, cap);
}

// Text appended to a buffer; once it does not fit, nothing more is.
typedef struct {
    char  *p;
    size_t len, cap;
    bool   over;
} Out;

__attribute__((format(printf, 2, 3))) static void put(Out *o, const char *fmt, ...)
{
    if (o->over) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(o->p + o->len, o->cap - o->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= o->cap - o->len) o->over = true;
    else o->len += (size_t)n;
}

// Visible ASCII and spaces only: a line break would add a header of its own, a
// quote would end a parameter early.
static bool plain(const char *s, const char *refused)
{
    if (!s || !*s) return false;
    for (; *s; s++)
        if ((unsigned char)*s < ' ' || (unsigned char)*s >= 0x7F || strchr(refused, *s)) return false;
    return true;
}

static void wipe(void *p, size_t len)
{
    volatile char *v = (volatile char *)p;
    while (len--) *v++ = 0;
}

size_t bl_sign_headers(const BlSignReq *rq, char *scratch, size_t scratch_size, char *headers, size_t cap)
{
    if (!headers || !cap) return 0;
    headers[0] = '\0';
    if (rq->token && !plain(rq->token, " ")) return 0;
    if (rq->sign && (!plain(rq->method, " \"") || !plain(rq->target_uri, " ") || !plain(rq->keyid, " \"") ||
                     !plain(rq->nonce, " \"") || !scratch || !scratch_size))
        return 0;

    char digest[64] = "";
    if (rq->body_sha256) {
        char b64[48];
        base64(rq->body_sha256, 32, "+/", true, b64, sizeof(b64));
        snprintf(digest, sizeof(digest), "sha-256=:%s:", b64);
    }
    Out h = { headers, 0, cap, false };
    if (rq->token) put(&h, "Authorization: Bearer %s\r\n", rq->token);
    if (digest[0]) put(&h, "Content-Digest: %s\r\n", digest);

    if (rq->sign) {
        char params[320];
        Out p = { params, 0, sizeof(params), false };
        put(&p, "(\"@method\" \"@target-uri\"%s%s);created=%lld;nonce=\"%s\";keyid=\"%s\";alg=\"ed25519\"",
            rq->token ? " \"authorization\"" : "", digest[0] ? " \"content-digest\"" : "", (long long)rq->created, rq->nonce,
            rq->keyid);
        Out base = { scratch, 0, scratch_size, false };
        put(&base, "\"@method\": %s\n\"@target-uri\": %s\n", rq->method, rq->target_uri);
        if (rq->token) put(&base, "\"authorization\": Bearer %s\n", rq->token);
        if (digest[0]) put(&base, "\"content-digest\": %s\n", digest);
        put(&base, "\"@signature-params\": %s", params);
        if (p.over || base.over) {
            h.over = true;
        } else {
            uint8_t signature[64];
            rq->sign(rq->sign_ctx, (const uint8_t *)scratch, base.len, signature);
            char b64[92];
            base64(signature, sizeof(signature), "+/", true, b64, sizeof(b64));
            put(&h, "Signature-Input: lantern=%s\r\nSignature: lantern=:%s:\r\n", params, b64);
        }
        wipe(scratch, scratch_size);
    }
    if (h.over) {
        wipe(headers, cap);
        return 0;
    }
    return h.len;
}

int64_t bl_http_date(const char *date)
{
    static const char MONTHS[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    char weekday[4], month[4];
    int day, year, hour, min, sec, end = 0;
    if (!date || sscanf(date, "%3[A-Za-z], %2d %3[A-Za-z] %4d %2d:%2d:%2d GMT%n", weekday, &day, month, &year, &hour, &min,
                        &sec, &end) != 7 || !end || date[end])
        return -1;
    const char *m = strstr(MONTHS, month);
    if (!m || strlen(month) != 3 || (m - MONTHS) % 3 || day < 1 || day > 31 || year < 1970 || hour < 0 || hour > 23 ||
        min < 0 || min > 59 || sec < 0 || sec > 60)
        return -1;
    const int mon = (int)(m - MONTHS) / 3 + 1;
    // Days since 1970-01-01 (Howard Hinnant's algorithm).
    const int y = year - (mon <= 2);
    const int era = y / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153u * (unsigned)(mon > 2 ? mon - 3 : mon + 9) + 2) / 5 + (unsigned)day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = (int64_t)era * 146097 + doe - 719468;
    return days * 86400 + hour * 3600 + min * 60 + sec;
}
