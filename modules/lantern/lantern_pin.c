// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "lantern_pin.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl_trace.h"

#ifndef __SWITCH2__
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
#include <psa/crypto.h>
#endif
#endif

static int nibble(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool lantern_pin_of_hex(uint8_t pin[LANTERN_PIN_SIZE], const char *hex)
{
    if (!hex || strlen(hex) != 2 * LANTERN_PIN_SIZE) return false;
    for (int i = 0; i < LANTERN_PIN_SIZE; i++) {
        const int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        pin[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

#ifndef __SWITCH2__

struct lantern_pin_state {
    mbedtls_ssl_context      ssl;
    mbedtls_ssl_config       config;
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context random;
    int                      wait_ms;   // one wait of the stream underneath
};

bool lantern_pin_of_key(uint8_t pin[LANTERN_PIN_SIZE], const void *spki, size_t len)
{
    const mbedtls_md_info_t *sha256 = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    return sha256 && spki && len && mbedtls_md(sha256, (const unsigned char *)spki, len, pin) == 0;
}

static int send_under(void *ctx, const unsigned char *buf, size_t len)
{
    LanternPinTls *t = (LanternPinTls *)ctx;
    return t->under.write(t->under.ctx, buf, len, t->state->wait_ms) == 0 ? (int)len : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int receive_under(void *ctx, unsigned char *buf, size_t len)
{
    LanternPinTls *t = (LanternPinTls *)ctx;
    const long n = t->under.read(t->under.ctx, buf, len, t->state->wait_ms);
    if (n > 0) return (int)n;
    return n == 0 ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_CONN_EOF;
}

static bool again(int rc) { return rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE; }

static void drop(LanternPinTls *t)
{
    struct lantern_pin_state *s = t->state;
    if (!s) return;
    mbedtls_ssl_free(&s->ssl);
    mbedtls_ssl_config_free(&s->config);
    mbedtls_ctr_drbg_free(&s->random);
    mbedtls_entropy_free(&s->entropy);
    free(s);
    t->state = NULL;
}

static void pin_close(void *vctx)
{
    LanternPinTls *t = (LanternPinTls *)vctx;
    if (!t->state) return;
    mbedtls_ssl_close_notify(&t->state->ssl);
    drop(t);
    t->under.close(t->under.ctx);
    BL_TRACE(BL_LOG_VERBOSE, "pinned", "closed");
}

static int failed(LanternPinTls *t, char *err, size_t err_size, const char *what, int rc)
{
    snprintf(err, err_size, "%s (TLS, -0x%04X)", what, (unsigned)-rc);
    BL_TRACE(BL_LOG_DEBUG, "pinned", "%s: -0x%04X", what, (unsigned)-rc);
    drop(t);
    t->under.close(t->under.ctx);
    return -1;
}

// An address in figures takes no server name (RFC 6066).
static bool is_address(const char *host)
{
    return strchr(host, ':') || host[strspn(host, "0123456789.")] == '\0';
}

static int pin_open(void *vctx, const char *host, uint16_t port, int timeout_ms, char *err, size_t err_size)
{
    LanternPinTls *t = (LanternPinTls *)vctx;
    t->changed = false;
    if (timeout_ms <= 0) timeout_ms = 10000;
    const uint64_t t0 = bl_now_ms();
    if (t->under.open(t->under.ctx, host, port, timeout_ms, err, err_size) < 0) return -1;
    struct lantern_pin_state *s = calloc(1, sizeof(*s));
    if (!s) {
        snprintf(err, err_size, "no memory for TLS");
        BL_TRACE(BL_LOG_WARN, "pinned", "no memory for TLS (%u B)", (unsigned)sizeof(*s));
        t->under.close(t->under.ctx);
        return -1;
    }
    t->state = s;
    s->wait_ms = timeout_ms;
    mbedtls_ssl_init(&s->ssl);
    mbedtls_ssl_config_init(&s->config);
    mbedtls_entropy_init(&s->entropy);
    mbedtls_ctr_drbg_init(&s->random);
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    // A desktop's 3.x does its crypto through PSA, which starts once.
    if (psa_crypto_init() != PSA_SUCCESS) return failed(t, err, err_size, "no crypto for TLS", MBEDTLS_ERR_SSL_INTERNAL_ERROR);
#endif
    int rc = mbedtls_ctr_drbg_seed(&s->random, mbedtls_entropy_func, &s->entropy, NULL, 0);
    if (rc) {
        BL_TRACE(BL_LOG_ERROR, "pinned", "no random for TLS: -0x%04X", (unsigned)-rc);
        return failed(t, err, err_size, "no random for TLS", rc);
    }
    rc = mbedtls_ssl_config_defaults(&s->config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc) return failed(t, err, err_size, "cannot set up TLS", rc);
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    // TLS 1.2, as the console's 2.28 speaks it: one behaviour to test.
    mbedtls_ssl_conf_min_tls_version(&s->config, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&s->config, MBEDTLS_SSL_VERSION_TLS1_2);
#else
    mbedtls_ssl_conf_min_version(&s->config, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
#endif
    // No authority is asked: the key is compared below, before a byte of the
    // request. The handshake still has the server prove it holds that key.
    mbedtls_ssl_conf_authmode(&s->config, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&s->config, mbedtls_ctr_drbg_random, &s->random);
    rc = mbedtls_ssl_setup(&s->ssl, &s->config);
    if (!rc && !is_address(host)) rc = mbedtls_ssl_set_hostname(&s->ssl, host);
    if (rc) return failed(t, err, err_size, "cannot set up TLS", rc);
    mbedtls_ssl_set_bio(&s->ssl, t, send_under, receive_under, NULL);

    const uint64_t deadline = bl_now_ms() + (uint64_t)timeout_ms;
    while ((rc = mbedtls_ssl_handshake(&s->ssl)) != 0) {
        if (!again(rc) || bl_now_ms() >= deadline) return failed(t, err, err_size, "TLS handshake failed", rc);
    }
    const mbedtls_x509_crt *peer = mbedtls_ssl_get_peer_cert(&s->ssl);
    uint8_t seen[LANTERN_PIN_SIZE];
    if (!peer || !lantern_pin_of_key(seen, peer->pk_raw.p, peer->pk_raw.len))
        return failed(t, err, err_size, "the server showed no key", MBEDTLS_ERR_SSL_BAD_INPUT_DATA);
    if (memcmp(seen, t->pin, sizeof(seen)) != 0) {
        t->changed = true;
        // A key's fingerprint is public (the server's pages show it).
        BL_TRACE(BL_LOG_DEBUG, "pinned", "another key: %02X%02X %02X%02X, pinned %02X%02X %02X%02X", seen[0], seen[1], seen[2],
                 seen[3], t->pin[0], t->pin[1], t->pin[2], t->pin[3]);
        snprintf(err, err_size, "the server's key is not the pinned one");
        drop(t);
        t->under.close(t->under.ctx);
        return -1;
    }
    BL_TRACE(BL_LOG_DEBUG, "pinned", "pinned key met, %s in %u ms", mbedtls_ssl_get_version(&s->ssl),
             (unsigned)(bl_now_ms() - t0));
    BL_TRACE(BL_LOG_VERBOSE, "pinned", "cipher %s", mbedtls_ssl_get_ciphersuite(&s->ssl));
    return 0;
}

static int pin_write(void *vctx, const void *buf, size_t len, int timeout_ms)
{
    LanternPinTls *t = (LanternPinTls *)vctx;
    if (!t->state) return -1;
    t->state->wait_ms = timeout_ms;
    const unsigned char *p = buf;
    const uint64_t deadline = bl_now_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 0);
    while (len > 0) {
        const int n = mbedtls_ssl_write(&t->state->ssl, p, len);
        if (n > 0) {
            BL_TRACE(BL_LOG_VERBOSE, "pinned", "wrote %d B", n);
            p += n;
            len -= (size_t)n;
        } else if (!again(n) || bl_now_ms() >= deadline) {
            BL_TRACE(BL_LOG_DEBUG, "pinned", "write failed: -0x%04X, %u B left", (unsigned)-n, (unsigned)len);
            return -1;
        }
    }
    return 0;
}

static long pin_read(void *vctx, void *buf, size_t len, int timeout_ms)
{
    LanternPinTls *t = (LanternPinTls *)vctx;
    if (!t->state) return -1;
    if (len == 0) return 0;
    t->state->wait_ms = timeout_ms;
    const int n = mbedtls_ssl_read(&t->state->ssl, buf, len);
    if (n > 0) {
        BL_TRACE(BL_LOG_VERBOSE, "pinned", "read %d B", n);
        return n;
    }
    if (again(n)) return 0;
    BL_TRACE(BL_LOG_DEBUG, "pinned", n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY ? "closed by the peer (-0x%04X)"
                                                                                  : "read failed: -0x%04X",
             (unsigned)-n);
    return -1;
}

#else   // a Switch 2: no mbedTLS in the plugin yet

bool lantern_pin_of_key(uint8_t pin[LANTERN_PIN_SIZE], const void *spki, size_t len)
{
    (void)pin;
    (void)spki;
    (void)len;
    return false;
}

static int pin_open(void *ctx, const char *host, uint16_t port, int timeout_ms, char *err, size_t err_size)
{
    LanternPinTls *t = (LanternPinTls *)ctx;
    (void)host;
    (void)port;
    (void)timeout_ms;
    t->changed = false;
    snprintf(err, err_size, "a pinned key cannot be checked on this console yet");
    return -1;
}

static int pin_write(void *ctx, const void *buf, size_t len, int timeout_ms)
{
    (void)ctx;
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return -1;
}

static long pin_read(void *ctx, void *buf, size_t len, int timeout_ms)
{
    (void)ctx;
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return -1;
}

static void pin_close(void *ctx) { (void)ctx; }

#endif

BlIo lantern_pin_io(LanternPinTls *tls, BlIo under, const uint8_t pin[LANTERN_PIN_SIZE])
{
    tls->under = under;
    tls->changed = false;
    tls->state = NULL;
    memcpy(tls->pin, pin, LANTERN_PIN_SIZE);
    BlIo io = { tls, pin_open, pin_write, pin_read, pin_close };
    return io;
}
