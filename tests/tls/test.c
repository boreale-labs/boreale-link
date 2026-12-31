// bl_tls against a faked ssl service: what a read makes of each answer of the
// service, and what a refused handshake leaves behind.
#include "check.h"

#include <string.h>

#define __SWITCH__ 1
#include "../../source/bl_tls.c"

// 123-205, ResultIoTimeout: how the service says a poll's wait ran out.
#define IO_TIMEOUT 0x00019A7Bu

static struct {
    Result handshake_rc, verify_rc, poll_rc, read_rc;
    u32    poll_events, read_len;
    s32    pending;
    int    reads, verify_asked, closed;
    char   journal[512];
} fake;

Result sslInitialize(u32 s) { (void)s; return 0; }
void   sslExit(void) {}
Result sslCreateContext(SslContext *c, u32 v) { (void)c; (void)v; return 0; }
void   sslContextClose(SslContext *c) { (void)c; }
Result sslContextImportServerPki(SslContext *c, const void *b, u32 n, u32 f, u64 *id)
{ (void)c; (void)b; (void)n; (void)f; *id = 1; return 0; }
Result sslContextCreateConnection(SslContext *c, SslConnection *n) { (void)c; (void)n; return 0; }
void   sslConnectionClose(SslConnection *c) { (void)c; fake.closed++; }
Result sslConnectionSetOption(SslConnection *c, u32 o, bool f) { (void)c; (void)o; (void)f; return 0; }
int    socketSslConnectionSetSocketDescriptor(SslConnection *c, int fd) { (void)c; (void)fd; return 0; }
Result sslConnectionSetHostName(SslConnection *c, const char *n, u32 l) { (void)c; (void)n; (void)l; return 0; }
Result sslConnectionSetIoMode(SslConnection *c, u32 m) { (void)c; (void)m; return 0; }
Result sslConnectionDoHandshake(SslConnection *c, u32 *a, u32 *b, void *d, u32 e)
{ (void)c; (void)a; (void)b; (void)d; (void)e; return fake.handshake_rc; }
Result sslConnectionGetVerifyCertError(SslConnection *c) { (void)c; fake.verify_asked++; return fake.verify_rc; }
Result sslConnectionPending(SslConnection *c, s32 *out) { (void)c; *out = fake.pending; return 0; }
Result sslConnectionPoll(SslConnection *c, u32 in, u32 *out, u32 t)
{ (void)c; (void)in; (void)t; *out = fake.poll_events; return fake.poll_rc; }
Result sslConnectionRead(SslConnection *c, void *buf, u32 n, u32 *out)
{
    (void)c;
    fake.reads++;
    *out = fake.read_len < n ? fake.read_len : n;
    memset(buf, 'x', *out);
    return fake.read_rc;
}
Result sslConnectionWrite(SslConnection *c, const void *b, u32 n, u32 *out) { (void)c; (void)b; *out = n; return 0; }

// The TCP stream underneath: connected, with no real socket.
static int  tcp_open(void *c, const char *h, uint16_t p, int t, char *e, size_t n)
{ (void)c; (void)h; (void)p; (void)t; (void)e; (void)n; return 0; }
BlIo        bl_tcp_io(BlTcp *tcp) { BlIo io = { tcp, tcp_open, NULL, NULL, NULL }; return io; }
uint64_t    bl_now_ms(void) { return 0; }

static void journal(BlLogLevel level, const char *module, const char *text)
{
    (void)level;
    (void)module;
    const size_t used = strlen(fake.journal);
    snprintf(fake.journal + used, sizeof(fake.journal) - used, "%s\n", text);
}

static BlIo opened(BlTls *tls)
{
    char err[160] = "";
    memset(&fake, 0, sizeof(fake));
    BlIo io = bl_tls_io(tls, NULL);
    CHECK(io.open(io.ctx, "broker.example.org", 8883, 1000, err, sizeof(err)) == 0);
    return io;
}

static void a_wait_that_runs_out_is_not_a_close(void)
{
    BlTls tls;
    BlIo io = opened(&tls);
    char buf[16];
    fake.poll_rc = IO_TIMEOUT;
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == 0);
    CHECK(io.read(io.ctx, buf, sizeof(buf), 0) == 0);
    CHECK(fake.reads == 0);
    // The connection is still there: what arrives next is read.
    fake.poll_rc = 0;
    fake.poll_events = SslPollEvent_Read;
    fake.read_len = 4;
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == 4);
    io.close(io.ctx);
}

static void the_rest_of_the_answers(void)
{
    BlTls tls;
    BlIo io = opened(&tls);
    char buf[16];
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == 0);   // no event, no error
    fake.poll_rc = MAKERESULT(123, 206);                  // aborted
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == -1);
    fake.poll_rc = 0;
    fake.poll_events = SslPollEvent_Read;
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == -1);  // readable, nothing: closed
    fake.read_rc = IO_TIMEOUT;                            // a read that gives up stays a failure
    fake.read_len = 4;
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == -1);
    fake.read_rc = 0;
    fake.pending = 4;
    fake.poll_rc = IO_TIMEOUT;                            // held by the service: no poll
    CHECK(io.read(io.ctx, buf, sizeof(buf), 500) == 4);
    io.close(io.ctx);
}

static void a_refused_certificate_stays_refused(void)
{
    BlTls tls;
    char err[160] = "";
    memset(&fake, 0, sizeof(fake));
    fake.handshake_rc = MAKERESULT(123, 207);
    fake.verify_rc = MAKERESULT(123, 303);
    BlIo io = bl_tls_io(&tls, NULL);
    CHECK(io.open(io.ctx, "broker.example.org", 8883, 1000, err, sizeof(err)) == -1);
    CHECK(strstr(err, "TLS handshake failed") != NULL);
    CHECK(fake.verify_asked == 1 && fake.closed == 1);
    char want[64];
    snprintf(want, sizeof(want), "verify result 0x%08X", (unsigned)fake.verify_rc);
    CHECK(strstr(fake.journal, want) != NULL);
}

int main(void)
{
    bl_trace_set(journal);
    bl_trace_level_set(BL_LOG_VERBOSE);
    a_wait_that_runs_out_is_not_a_close();
    the_rest_of_the_answers();
    a_refused_certificate_stays_refused();
    CHECK_DONE("tls: all checks passed");
}
