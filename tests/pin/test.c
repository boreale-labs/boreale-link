// lantern_pin against Lantern's SPKI vectors, then against a real TLS server on
// the loopback (mbedTLS, a key and a certificate made here): the pinned key is
// talked to, another one gets nothing.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/ssl.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
#include <psa/crypto.h>
#endif

#include "lantern_pin.h"
#include "check.h"
#include "vectors.h"

static void test_vectors(void)
{
    for (size_t i = 0; i < sizeof(SPKI_VECTORS) / sizeof(SPKI_VECTORS[0]); i++) {
        mbedtls_x509_crt crt;
        mbedtls_x509_crt_init(&crt);
        REQUIRE(mbedtls_x509_crt_parse(&crt, (const unsigned char *)SPKI_VECTORS[i].pem, strlen(SPKI_VECTORS[i].pem) + 1) == 0);
        uint8_t got[LANTERN_PIN_SIZE], want[LANTERN_PIN_SIZE];
        REQUIRE(lantern_pin_of_hex(want, SPKI_VECTORS[i].spki));
        CHECK(lantern_pin_of_key(got, crt.pk_raw.p, crt.pk_raw.len) && !memcmp(got, want, sizeof(got)));
        mbedtls_x509_crt_free(&crt);
    }
    uint8_t pin[LANTERN_PIN_SIZE];
    char hex[2 * LANTERN_PIN_SIZE + 2];
    memset(hex, 'a', sizeof(hex));
    hex[sizeof(hex) - 1] = '\0';
    CHECK(!lantern_pin_of_hex(pin, hex));   // too long
    hex[2 * LANTERN_PIN_SIZE] = '\0';
    CHECK(lantern_pin_of_hex(pin, hex) && pin[0] == 0xaa);
    hex[5] = 'g';
    CHECK(!lantern_pin_of_hex(pin, hex));
    CHECK(!lantern_pin_of_hex(pin, "") && !lantern_pin_of_hex(pin, NULL));
}

// ---- the server ----

typedef struct {
    mbedtls_entropy_context  entropy;
    mbedtls_ctr_drbg_context random;
    mbedtls_pk_context       key;
    unsigned char            der[2048];
    int                      der_len;
    uint8_t                  pin[LANTERN_PIN_SIZE];
} Identity;

static void make_identity(Identity *id)
{
    mbedtls_entropy_init(&id->entropy);
    mbedtls_ctr_drbg_init(&id->random);
    REQUIRE(mbedtls_ctr_drbg_seed(&id->random, mbedtls_entropy_func, &id->entropy, NULL, 0) == 0);
    mbedtls_pk_init(&id->key);
    REQUIRE(mbedtls_pk_setup(&id->key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0);
    REQUIRE(mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(id->key), mbedtls_ctr_drbg_random, &id->random) == 0);

    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
#if MBEDTLS_VERSION_NUMBER >= 0x03040000
    unsigned char serial[1] = { 1 };
    REQUIRE(mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof(serial)) == 0);
#else
    mbedtls_mpi serial;
    mbedtls_mpi_init(&serial);
    REQUIRE(mbedtls_mpi_lset(&serial, 1) == 0 && mbedtls_x509write_crt_set_serial(&w, &serial) == 0);
#endif
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &id->key);
    mbedtls_x509write_crt_set_issuer_key(&w, &id->key);
    REQUIRE(mbedtls_x509write_crt_set_subject_name(&w, "CN=shelf.example.org") == 0);
    REQUIRE(mbedtls_x509write_crt_set_issuer_name(&w, "CN=shelf.example.org") == 0);
    // Expired on purpose: a pinned key is not asked its dates.
    REQUIRE(mbedtls_x509write_crt_set_validity(&w, "20200101000000", "20200102000000") == 0);
    unsigned char out[2048];
    const int n = mbedtls_x509write_crt_der(&w, out, sizeof(out), mbedtls_ctr_drbg_random, &id->random);
    REQUIRE(n > 0);
    memcpy(id->der, out + sizeof(out) - n, (size_t)n);   // written from the end
    id->der_len = n;

    unsigned char pub[512], sum[32];
    const int p = mbedtls_pk_write_pubkey_der(&id->key, pub, sizeof(pub));
    REQUIRE(p > 0);
    REQUIRE(mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), pub + sizeof(pub) - p, (size_t)p, sum) == 0);
    memcpy(id->pin, sum, sizeof(sum));
    mbedtls_x509write_crt_free(&w);
#if MBEDTLS_VERSION_NUMBER < 0x03040000
    mbedtls_mpi_free(&serial);
#endif
}

static int raw_send(void *ctx, const unsigned char *buf, size_t len)
{
    const long n = send(*(int *)ctx, buf, len, 0);
    return n < 0 ? -1 : (int)n;
}

static int raw_recv(void *ctx, unsigned char *buf, size_t len)
{
    const long n = recv(*(int *)ctx, buf, len, 0);
    return n <= 0 ? -1 : (int)n;
}

// One connection: echoes what it reads, says in `told` how many bytes of a
// request reached it, then ends.
static void serve(Identity *id, int listener, int told)
{
    int fd = accept(listener, NULL, NULL);
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt crt;
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&config);
    mbedtls_x509_crt_init(&crt);
    unsigned char buf[256];
    int got = 0;
    if (fd >= 0 && mbedtls_x509_crt_parse_der(&crt, id->der, (size_t)id->der_len) == 0 &&
        mbedtls_ssl_config_defaults(&config, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) == 0 &&
        mbedtls_ssl_conf_own_cert(&config, &crt, &id->key) == 0) {
        mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &id->random);
        if (mbedtls_ssl_setup(&ssl, &config) == 0) {
            mbedtls_ssl_set_bio(&ssl, &fd, raw_send, raw_recv, NULL);
            if (mbedtls_ssl_handshake(&ssl) == 0) {
                got = mbedtls_ssl_read(&ssl, buf, sizeof(buf));
                if (got > 0) mbedtls_ssl_write(&ssl, buf, (size_t)got);
                mbedtls_ssl_close_notify(&ssl);
            }
        }
    }
    if (got < 0) got = 0;
    if (write(told, &got, sizeof(got)) != sizeof(got)) _exit(1);
    _exit(0);
}

typedef struct {
    int      port, told;
    pid_t    pid;
} Served;

static Served start(Identity *id)
{
    const int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t len = sizeof(at);
    REQUIRE(listener >= 0 && bind(listener, (struct sockaddr *)&at, len) == 0 && listen(listener, 1) == 0 &&
            getsockname(listener, (struct sockaddr *)&at, &len) == 0);
    int pipes[2];
    REQUIRE(pipe(pipes) == 0);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) serve(id, listener, pipes[1]);
    close(listener);
    close(pipes[1]);
    return (Served){ ntohs(at.sin_port), pipes[0], pid };
}

// How many bytes of a request the server got.
static int ended(Served *s)
{
    int got = -1;
    if (read(s->told, &got, sizeof(got)) != sizeof(got)) got = -1;
    close(s->told);
    waitpid(s->pid, NULL, 0);
    return got;
}

static void test_server(Identity *id)
{
    LanternPinTls tls = { 0 };
    BlTcp tcp;
    char err[160] = "";

    Served s = start(id);
    BlIo io = lantern_pin_io(&tls, bl_tcp_io(&tcp), id->pin);
    REQUIRE(io.open(io.ctx, "127.0.0.1", (uint16_t)s.port, 5000, err, sizeof(err)) == 0);
    CHECK(!tls.changed);
    CHECK(io.write(io.ctx, "hello", 5, 5000) == 0);
    char back[16];
    long n = 0;
    for (int i = 0; i < 100 && n == 0; i++) n = io.read(io.ctx, back, sizeof(back), 100);
    CHECK(n == 5 && !memcmp(back, "hello", 5));
    for (n = 0; n == 0;) n = io.read(io.ctx, back, sizeof(back), 100);
    CHECK(n == -1);   // closed
    io.close(io.ctx);
    io.close(io.ctx);
    CHECK(tls.state == NULL && ended(&s) == 5);

    // Another key than the pinned one: refused, nothing written to the server.
    uint8_t other[LANTERN_PIN_SIZE];
    memcpy(other, id->pin, sizeof(other));
    other[31] ^= 1;
    s = start(id);
    io = lantern_pin_io(&tls, bl_tcp_io(&tcp), other);
    CHECK(io.open(io.ctx, "127.0.0.1", (uint16_t)s.port, 5000, err, sizeof(err)) == -1);
    CHECK(tls.changed && tls.state == NULL && strstr(err, "pinned"));
    CHECK(io.write(io.ctx, "hello", 5, 100) == -1);
    CHECK(ended(&s) == 0);

    // Nobody there: a failure, not a changed key.
    io = lantern_pin_io(&tls, bl_tcp_io(&tcp), id->pin);
    CHECK(io.open(io.ctx, "127.0.0.1", (uint16_t)s.port, 1000, err, sizeof(err)) == -1);
    CHECK(!tls.changed);
    io.close(io.ctx);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
#if MBEDTLS_VERSION_NUMBER >= 0x03000000
    REQUIRE(psa_crypto_init() == PSA_SUCCESS);   // the server's side
#endif
    test_vectors();
    static Identity id;
    make_identity(&id);
    test_server(&id);
    mbedtls_pk_free(&id.key);
    mbedtls_ctr_drbg_free(&id.random);
    mbedtls_entropy_free(&id.entropy);
    return CHECK_DONE("pin: vectors and a TLS server passed");
}
