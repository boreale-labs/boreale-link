// probe_link — see probe_link.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_link.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define POLL_MS 100   // how long a wait goes without asking `alive`

ProbeLinkGate probe_link_gate(bool setting_read, bool setting_restricted, bool answer_read, bool answer_available)
{
    if (setting_read) return setting_restricted ? ProbeLinkGate_Restricted : ProbeLinkGate_Allowed;
    if (answer_read) return answer_available ? ProbeLinkGate_Allowed : ProbeLinkGate_Restricted;
    return ProbeLinkGate_Unknown;
}

// ---- the rounds ----

const char *probe_link_round_name(unsigned round)
{
    switch (round) {
    case ProbeLinkRound_Default: return "default channel";
    case ProbeLinkRound_5GHz:    return "5 GHz";
    default:                     return "?";
    }
}

static const uint8_t ADVERT_MAGIC[4]  = {'B', 'L', 'P', 'A'};
static const uint8_t HELLO_MAGIC[4]   = {'B', 'L', 'P', 'H'};
static const uint8_t TRAILER_MAGIC[4] = {'B', 'L', 'P', 'T'};

void probe_link_advert(uint8_t out[PROBE_LINK_ADVERT_SIZE], unsigned round)
{
    memset(out, 0, PROBE_LINK_ADVERT_SIZE);
    memcpy(out, ADVERT_MAGIC, 4);
    out[4] = PROBE_LINK_SCHEMA;
    out[5] = (uint8_t)round;
}

int probe_link_advert_round(const uint8_t *data, size_t size)
{
    if (!data || size < PROBE_LINK_ADVERT_SIZE || memcmp(data, ADVERT_MAGIC, 4) != 0) return -1;
    if (data[4] != PROBE_LINK_SCHEMA || data[5] >= ProbeLinkRound_Count) return -1;
    return data[5];
}

// ---- sockets ----

static bool would_block(int e)
{
    return e == EAGAIN || e == EWOULDBLOCK || e == EINTR;
}

static bool set_nonblocking(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void close_keep_errno(int fd)
{
    const int e = errno;
    close(fd);
    errno = e;
}

static struct sockaddr_in address(uint32_t addr, uint16_t port)
{
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family      = AF_INET;
    sa.sin_addr.s_addr = htonl(addr);
    sa.sin_port        = htons(port);
    return sa;
}

int probe_link_listen(uint32_t addr, uint16_t *port)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    const int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));   // the second round takes the same port
    struct sockaddr_in sa = address(addr, *port);
    socklen_t len = sizeof(sa);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 2) != 0 || !set_nonblocking(fd) ||
        getsockname(fd, (struct sockaddr *)&sa, &len) != 0) {
        close_keep_errno(fd);
        return -1;
    }
    *port = ntohs(sa.sin_port);
    return fd;
}

int probe_link_accept(int listener, uint32_t wait_ms, const ProbeLinkHooks *hooks)
{
    const uint64_t start = hooks->now_ms(hooks->ctx);
    for (;;) {
        const int fd = accept(listener, NULL, NULL);
        if (fd >= 0) {
            if (set_nonblocking(fd)) return fd;
            close_keep_errno(fd);
            return -1;
        }
        if (!would_block(errno)) return -1;
        if (!hooks->alive(hooks->ctx)) {
            errno = ECANCELED;
            return -1;
        }
        if (hooks->now_ms(hooks->ctx) - start >= wait_ms) {
            errno = ETIMEDOUT;
            return -1;
        }
        struct pollfd p = {listener, POLLIN, 0};
        poll(&p, 1, POLL_MS);
    }
}

// One attempt: a connected socket, or -1 with errno.
static int connect_once(uint32_t addr, uint16_t port, uint64_t deadline, const ProbeLinkHooks *hooks)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (!set_nonblocking(fd)) {
        close_keep_errno(fd);
        return -1;
    }
    const struct sockaddr_in sa = address(addr, port);
    if (connect(fd, (const struct sockaddr *)&sa, sizeof(sa)) == 0) return fd;
    int e = errno;
    while (e == EINPROGRESS || would_block(e)) {
        struct pollfd p = {fd, POLLOUT, 0};
        if (poll(&p, 1, POLL_MS) > 0) {
            socklen_t len = sizeof(e);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len) != 0) e = errno;
            if (e == 0) return fd;
            break;
        }
        if (!hooks->alive(hooks->ctx)) e = ECANCELED;
        else if (hooks->now_ms(hooks->ctx) >= deadline) e = ETIMEDOUT;
    }
    close(fd);
    errno = e;
    return -1;
}

int probe_link_connect(uint32_t addr, uint16_t port, uint32_t wait_ms, const ProbeLinkHooks *hooks)
{
    const uint64_t deadline = hooks->now_ms(hooks->ctx) + wait_ms;
    for (;;) {
        const int fd = connect_once(addr, port, deadline, hooks);
        if (fd >= 0) return fd;
        const int e = errno;
        if (e == ECANCELED || hooks->now_ms(hooks->ctx) >= deadline) return -1;
        if (!hooks->alive(hooks->ctx)) {
            errno = ECANCELED;
            return -1;
        }
        usleep(POLL_MS * 1000);   // refused: it is not listening yet
        errno = e;
    }
}

// ---- waiting for a socket ----

typedef struct {
    const ProbeLinkHooks *hooks;
    uint64_t moved_at;   // the last time a byte went through
    uint64_t asked_at;   // the last time `alive` was asked
} Watch;

static uint64_t clock_ms(const Watch *w)
{
    return w->hooks->now_ms(w->hooks->ctx);
}

static void watch_start(Watch *w, const ProbeLinkHooks *hooks)
{
    w->hooks    = hooks;
    w->moved_at = w->asked_at = hooks->now_ms(hooks->ctx);
}

// Asks `alive` when it is due, also while bytes flow without a pause.
static bool watch_alive(Watch *w)
{
    const uint64_t now = clock_ms(w);
    if (now - w->asked_at < POLL_MS) return true;
    w->asked_at = now;
    return w->hooks->alive(w->hooks->ctx);
}

// After a call that would block: waits a little. Done means "try again".
static ProbeLinkEnd watch_wait(Watch *w, int fd, short events)
{
    struct pollfd p = {fd, events, 0};
    poll(&p, 1, POLL_MS);
    if (!watch_alive(w)) return ProbeLinkEnd_Stopped;
    return clock_ms(w) - w->moved_at >= PROBE_LINK_STALL_MS ? ProbeLinkEnd_Stalled : ProbeLinkEnd_Done;
}

#ifdef MSG_NOSIGNAL
#define SEND_FLAGS MSG_NOSIGNAL   // a side that went away is an error, not a signal
#else
#define SEND_FLAGS 0
#endif

static ProbeLinkEnd send_all(int fd, const uint8_t *data, size_t size, const ProbeLinkHooks *hooks, int *error)
{
    Watch w;
    watch_start(&w, hooks);
    while (size) {
        const ssize_t n = send(fd, data, size, SEND_FLAGS);
        if (n > 0) {
            data += n;
            size -= (size_t)n;
            w.moved_at = clock_ms(&w);
            continue;
        }
        if (n < 0 && !would_block(errno)) {
            if (error) *error = errno;
            return ProbeLinkEnd_Error;
        }
        const ProbeLinkEnd e = watch_wait(&w, fd, POLLOUT);
        if (e != ProbeLinkEnd_Done) return e;
    }
    return ProbeLinkEnd_Done;
}

static ProbeLinkEnd recv_all(int fd, uint8_t *data, size_t size, const ProbeLinkHooks *hooks, int *error)
{
    Watch w;
    watch_start(&w, hooks);
    while (size) {
        const ssize_t n = recv(fd, data, size, 0);
        if (n == 0) return ProbeLinkEnd_Closed;
        if (n > 0) {
            data += n;
            size -= (size_t)n;
            w.moved_at = clock_ms(&w);
            continue;
        }
        if (!would_block(errno)) {
            if (error) *error = errno;
            return ProbeLinkEnd_Error;
        }
        const ProbeLinkEnd e = watch_wait(&w, fd, POLLIN);
        if (e != ProbeLinkEnd_Done) return e;
    }
    return ProbeLinkEnd_Done;
}

// ---- the frames ----

#define HELLO_SIZE   8    // magic, schema, round, direction, 0
#define TRAILER_SIZE 20   // magic, schema, intact, 0, 0, ms (u32), bytes (u64), little endian

static void put_le(uint8_t *out, uint64_t v, unsigned bytes)
{
    for (unsigned i = 0; i < bytes; i++) out[i] = (uint8_t)(v >> (8u * i));
}

static uint64_t get_le(const uint8_t *in, unsigned bytes)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < bytes; i++) v |= (uint64_t)in[i] << (8u * i);
    return v;
}

ProbeLinkEnd probe_link_hello_send(int fd, unsigned round, ProbeLinkDir dir, const ProbeLinkHooks *hooks)
{
    uint8_t b[HELLO_SIZE] = {0};
    memcpy(b, HELLO_MAGIC, 4);
    b[4] = PROBE_LINK_SCHEMA;
    b[5] = (uint8_t)round;
    b[6] = (uint8_t)dir;
    return send_all(fd, b, sizeof(b), hooks, NULL);
}

ProbeLinkEnd probe_link_hello_read(int fd, unsigned *round, ProbeLinkDir *dir, const ProbeLinkHooks *hooks)
{
    uint8_t b[HELLO_SIZE];
    const ProbeLinkEnd e = recv_all(fd, b, sizeof(b), hooks, NULL);
    if (e != ProbeLinkEnd_Done) return e;
    if (memcmp(b, HELLO_MAGIC, 4) != 0 || b[4] != PROBE_LINK_SCHEMA || b[5] >= ProbeLinkRound_Count || b[6] >= ProbeLinkDir_Count)
        return ProbeLinkEnd_Closed;
    *round = b[5];
    *dir   = (ProbeLinkDir)b[6];
    return ProbeLinkEnd_Done;
}

// ---- the bytes ----

// The block that is sent over and over, the same on both sides: what is received
// is compared with it, so a rate is never given for bytes that arrived wrong.
static const uint8_t *pattern(void)
{
    static uint8_t block[PROBE_LINK_BLOCK];
    static bool    ready;
    if (!ready) {
        uint32_t x = 0x9E3779B9u;
        for (size_t i = 0; i < sizeof(block); i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            block[i] = (uint8_t)x;
        }
        ready = true;
    }
    return block;
}

static bool matches(const uint8_t *data, size_t size, uint64_t offset)
{
    const uint8_t *want = pattern();
    while (size) {
        const size_t at = (size_t)(offset % PROBE_LINK_BLOCK);
        const size_t n  = size < PROBE_LINK_BLOCK - at ? size : PROBE_LINK_BLOCK - at;
        if (memcmp(data, want + at, n) != 0) return false;
        data += n;
        size -= n;
        offset += n;
    }
    return true;
}

void probe_link_send(int fd, uint64_t total, uint32_t limit_ms, const ProbeLinkHooks *hooks, ProbeLinkResult *out)
{
    memset(out, 0, sizeof(*out));
    const uint8_t *block = pattern();
    uint64_t sent = 0;
    bool     cut  = false;
    Watch    w;
    watch_start(&w, hooks);
    const uint64_t start = w.moved_at;
    while (sent < total) {
        if (clock_ms(&w) - start >= limit_ms) {
            cut = true;
            break;
        }
        const size_t at = (size_t)(sent % PROBE_LINK_BLOCK);
        const size_t n  = total - sent < PROBE_LINK_BLOCK - at ? (size_t)(total - sent) : PROBE_LINK_BLOCK - at;
        const ssize_t k = send(fd, block + at, n, SEND_FLAGS);
        if (k > 0) {
            sent += (uint64_t)k;
            w.moved_at = clock_ms(&w);
            if (hooks->progress) hooks->progress(hooks->ctx, sent, (uint32_t)(w.moved_at - start));
            if (watch_alive(&w)) continue;
            out->end = ProbeLinkEnd_Stopped;
        } else if (k < 0 && !would_block(errno)) {
            out->error = errno;
            out->end   = ProbeLinkEnd_Error;
        } else {
            out->end = watch_wait(&w, fd, POLLOUT);
        }
        if (out->end != ProbeLinkEnd_Done) {
            out->bytes = sent;   // this side's count: the other one's never came
            out->ms    = (uint32_t)(clock_ms(&w) - start);
            return;
        }
    }
    shutdown(fd, SHUT_WR);

    uint8_t t[TRAILER_SIZE];
    out->end = recv_all(fd, t, sizeof(t), hooks, &out->error);
    if (out->end == ProbeLinkEnd_Done && (memcmp(t, TRAILER_MAGIC, 4) != 0 || t[4] != PROBE_LINK_SCHEMA)) out->end = ProbeLinkEnd_Closed;
    if (out->end != ProbeLinkEnd_Done) {
        out->bytes = sent;
        out->ms    = (uint32_t)(clock_ms(&w) - start);
        return;
    }
    out->intact = t[5] == 1;
    out->ms     = (uint32_t)get_le(t + 8, 4);
    out->bytes  = get_le(t + 12, 8);
    if (out->bytes != sent) out->intact = false;
    if (cut) out->end = ProbeLinkEnd_TimeLimit;
}

void probe_link_receive(int fd, uint64_t total, const ProbeLinkHooks *hooks, ProbeLinkResult *out)
{
    static uint8_t buf[PROBE_LINK_BLOCK];
    memset(out, 0, sizeof(*out));
    out->intact = true;
    Watch w;
    watch_start(&w, hooks);
    uint64_t start = w.moved_at;
    for (;;) {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n == 0) break;   // the sender has said everything
        if (n > 0) {
            const uint64_t now = clock_ms(&w);
            if (!out->bytes) start = now;
            if (out->intact && !matches(buf, (size_t)n, out->bytes)) out->intact = false;
            out->bytes += (uint64_t)n;
            out->ms    = (uint32_t)(now - start);
            w.moved_at = now;
            if (hooks->progress) hooks->progress(hooks->ctx, out->bytes, out->ms);
            if (out->bytes > total) {   // more than agreed: not our sender
                out->end    = ProbeLinkEnd_Closed;
                out->intact = false;
                return;
            }
            if (watch_alive(&w)) continue;
            out->end = ProbeLinkEnd_Stopped;
            return;
        }
        if (!would_block(errno)) {
            out->error = errno;
            out->end   = ProbeLinkEnd_Error;
            return;
        }
        out->end = watch_wait(&w, fd, POLLIN);
        if (out->end != ProbeLinkEnd_Done) return;
    }
    if (!out->bytes) {
        out->end    = ProbeLinkEnd_Closed;
        out->intact = false;
        return;
    }
    uint8_t t[TRAILER_SIZE] = {0};
    memcpy(t, TRAILER_MAGIC, 4);
    t[4] = PROBE_LINK_SCHEMA;
    t[5] = out->intact ? 1 : 0;
    put_le(t + 8, out->ms, 4);
    put_le(t + 12, out->bytes, 8);
    out->end = send_all(fd, t, sizeof(t), hooks, &out->error);
    if (out->end == ProbeLinkEnd_Done && out->bytes < total) out->end = ProbeLinkEnd_TimeLimit;
}

// ---- the words ----

const char *probe_link_end_name(ProbeLinkEnd end)
{
    switch (end) {
    case ProbeLinkEnd_Done:      return "done";
    case ProbeLinkEnd_TimeLimit: return "cut before the end";
    case ProbeLinkEnd_Stalled:   return "stalled";
    case ProbeLinkEnd_Closed:    return "closed by the other side";
    case ProbeLinkEnd_Error:     return "socket error";
    case ProbeLinkEnd_Stopped:   return "stopped here";
    default:                     return "?";
    }
}

bool probe_link_measured(const ProbeLinkResult *r)
{
    return (r->end == ProbeLinkEnd_Done || r->end == ProbeLinkEnd_TimeLimit) && r->intact && r->bytes && r->ms;
}

unsigned probe_link_rate(const ProbeLinkResult *r)
{
    // bytes per ms is kB/s: a hundred of them make a tenth of a MB/s.
    return probe_link_measured(r) ? (unsigned)((r->bytes / r->ms + 50u) / 100u) : 0;
}

const char *probe_link_hint(uint32_t rc)
{
    switch (rc) {
    case 0xC2CB: return "the network belongs to another title: start the probe from the album, not over a game";
    case 0x2ECB: return "reported by others when a Switch 2 joins, cause unknown";
    default:     return NULL;
    }
}

static void put(char *out, size_t cap, size_t *len, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void put(char *out, size_t cap, size_t *len, const char *fmt, ...)
{
    if (*len + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(out + *len, cap - *len, fmt, ap);
    va_end(ap);
    if (n > 0) *len += (size_t)n < cap - *len ? (size_t)n : cap - *len - 1;
}

size_t probe_link_summary(const ProbeLinkRoundResult *rounds, size_t count, char *out, size_t cap)
{
    if (!out || !cap) return 0;
    size_t len = 0;
    bool   any = false;
    out[0] = '\0';
    for (size_t i = 0; i < count; i++) {
        if (!rounds[i].linked) continue;
        put(out, cap, &len, "%sch %d ", any ? ", " : "", rounds[i].channel);
        for (unsigned d = 0; d < ProbeLinkDir_Count; d++) {
            const ProbeLinkResult *r = &rounds[i].way[d];
            if (d) put(out, cap, &len, "/");
            if (probe_link_measured(r)) put(out, cap, &len, "%u.%u", probe_link_rate(r) / 10u, probe_link_rate(r) % 10u);
            else put(out, cap, &len, "-");
        }
        any = true;
    }
    if (any) put(out, cap, &len, " MB/s");
    else put(out, cap, &len, "NO-LINK");
    return len;
}
