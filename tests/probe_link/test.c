// probe_link: the direct link's announcement, its timed transfers (both ends over the loopback),
// the parental rule and the verdict of T22 and T23.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include "probe_link.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define LOOPBACK 0x7F000001u
#define MIB      (1024ULL * 1024ULL)

// ---- the hooks ----

typedef struct {
    unsigned    speed;     // the clock runs this many times faster than the real one
    atomic_bool stop;
    uint64_t    seen;      // the last progress
} Side;

static uint64_t side_now(void *ctx)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u) * ((Side *)ctx)->speed;
}

static bool side_alive(void *ctx) { return !atomic_load(&((Side *)ctx)->stop); }

static void side_progress(void *ctx, uint64_t bytes, uint32_t ms)
{
    (void)ms;
    ((Side *)ctx)->seen = bytes;
}

static ProbeLinkHooks hooks_of(Side *s) { return (ProbeLinkHooks){side_now, side_alive, side_progress, s}; }

static void side_init(Side *s, unsigned speed)
{
    s->speed = speed;
    s->seen  = 0;
    atomic_init(&s->stop, false);
}

// ---- the parental rule ----

static void test_gate(void)
{
    // The setting decides when it was read, whatever the system answers.
    CHECK(probe_link_gate(true, false, true, true) == ProbeLinkGate_Allowed);
    CHECK(probe_link_gate(true, false, true, false) == ProbeLinkGate_Allowed);
    CHECK(probe_link_gate(true, true, true, true) == ProbeLinkGate_Restricted);
    CHECK(probe_link_gate(true, true, false, false) == ProbeLinkGate_Restricted);
    // Unread: the system's answer. Neither: refused.
    CHECK(probe_link_gate(false, false, true, true) == ProbeLinkGate_Allowed);
    CHECK(probe_link_gate(false, false, true, false) == ProbeLinkGate_Restricted);
    CHECK(probe_link_gate(false, false, false, false) == ProbeLinkGate_Unknown);
    CHECK(probe_link_gate(false, false, false, true) == ProbeLinkGate_Unknown);
}

static void test_advert(void)
{
    uint8_t a[PROBE_LINK_ADVERT_SIZE];
    for (unsigned r = 0; r < ProbeLinkRound_Count; r++) {
        probe_link_advert(a, r);
        CHECK(probe_link_advert_round(a, sizeof(a)) == (int)r);
        CHECK(strcmp(probe_link_round_name(r), "?") != 0);
    }
    CHECK(probe_link_advert_round(NULL, 8) == -1 && probe_link_advert_round(a, 7) == -1);
    a[4] = PROBE_LINK_SCHEMA + 1;   // newer: as absent
    CHECK(probe_link_advert_round(a, sizeof(a)) == -1);
    probe_link_advert(a, ProbeLinkRound_Count);
    CHECK(probe_link_advert_round(a, sizeof(a)) == -1);
    probe_link_advert(a, 0);
    a[0] ^= 1;
    CHECK(probe_link_advert_round(a, sizeof(a)) == -1);
}

// ---- both ends ----

typedef struct {
    Side            side;
    uint16_t        port;
    unsigned        round;
    ProbeLinkDir    dir;
    uint64_t        total;
    uint32_t        limit;
    ProbeLinkResult result;
    ProbeLinkEnd    hello;
    int             fd;
} Joiner;

static void *joiner_main(void *arg)
{
    Joiner *j = (Joiner *)arg;
    const ProbeLinkHooks h = hooks_of(&j->side);
    j->fd = probe_link_connect(LOOPBACK, j->port, 5000, &h);
    if (j->fd < 0) return NULL;
    j->hello = probe_link_hello_send(j->fd, j->round, j->dir, &h);
    if (j->dir == ProbeLinkDir_ToOpener) probe_link_send(j->fd, j->total, j->limit, &h, &j->result);
    else probe_link_receive(j->fd, j->total, &h, &j->result);
    close(j->fd);
    return NULL;
}

static void test_transfer(ProbeLinkDir dir, uint64_t total, uint32_t limit, ProbeLinkEnd want)
{
    Side opener;
    side_init(&opener, 1);
    const ProbeLinkHooks h = hooks_of(&opener);
    Joiner j = {.round = 1, .dir = dir, .total = total, .limit = limit};
    side_init(&j.side, 1);
    const int listener = probe_link_listen(LOOPBACK, &j.port);
    if (!CHECK(listener >= 0 && j.port)) return;
    pthread_t t;
    REQUIRE(pthread_create(&t, NULL, joiner_main, &j) == 0);
    const int fd = probe_link_accept(listener, 5000, &h);
    REQUIRE(fd >= 0);
    unsigned     round = 9;
    ProbeLinkDir got   = ProbeLinkDir_Count;
    CHECK(probe_link_hello_read(fd, &round, &got, &h) == ProbeLinkEnd_Done && round == 1 && got == dir);
    ProbeLinkResult r;
    if (dir == ProbeLinkDir_ToJoiner) probe_link_send(fd, total, limit, &h, &r);
    else probe_link_receive(fd, total, &h, &r);
    close(fd);
    close(listener);
    pthread_join(t, NULL);

    // Both sides end with the receiving side's count.
    CHECK(j.hello == ProbeLinkEnd_Done && r.end == want && j.result.end == want);
    CHECK(r.bytes == j.result.bytes && r.ms == j.result.ms && r.intact && j.result.intact);
    if (want == ProbeLinkEnd_Done) CHECK(r.bytes == total && opener.seen == total && j.side.seen == total);
    else CHECK(r.bytes > 0 && r.bytes < total);
}

// ---- what goes wrong ----

static void pair(int fd[2])
{
    Side s;
    side_init(&s, 1);
    const ProbeLinkHooks h = hooks_of(&s);
    uint16_t port = 0;
    const int listener = probe_link_listen(LOOPBACK, &port);
    REQUIRE(listener >= 0);
    fd[0] = probe_link_connect(LOOPBACK, port, 2000, &h);
    fd[1] = probe_link_accept(listener, 2000, &h);
    REQUIRE(fd[0] >= 0 && fd[1] >= 0);
    close(listener);
}

static void test_failures(void)
{
    Side s;
    side_init(&s, 100);   // ten seconds of silence last a tenth
    const ProbeLinkHooks h = hooks_of(&s);
    ProbeLinkResult r;
    int fd[2];

    // Nobody comes, nobody listens; then the person stops the wait.
    uint16_t port = 0;
    int listener = probe_link_listen(LOOPBACK, &port);
    CHECK(probe_link_accept(listener, 1000, &h) == -1 && errno == ETIMEDOUT);
    atomic_store(&s.stop, true);
    CHECK(probe_link_accept(listener, 1000000, &h) == -1 && errno == ECANCELED);
    close(listener);
    CHECK(probe_link_connect(LOOPBACK, port, 1000000, &h) == -1 && errno == ECANCELED);
    atomic_store(&s.stop, false);
    CHECK(probe_link_connect(LOOPBACK, port, 1000, &h) == -1);

    // Silence on both roles: stalled. (The sender fills the buffers, then waits.)
    pair(fd);
    probe_link_receive(fd[0], MIB, &h, &r);
    CHECK(r.end == ProbeLinkEnd_Stalled && !probe_link_measured(&r));
    probe_link_send(fd[0], 64 * MIB, 1000000, &h, &r);
    CHECK(r.end == ProbeLinkEnd_Stalled && r.bytes < 64 * MIB && !probe_link_measured(&r));
    close(fd[0]);
    close(fd[1]);

    // Stopped in the middle.
    pair(fd);
    atomic_store(&s.stop, true);
    probe_link_receive(fd[0], MIB, &h, &r);
    CHECK(r.end == ProbeLinkEnd_Stopped);
    atomic_store(&s.stop, false);
    close(fd[1]);
    // The other side went away: before a byte for the receiver, without a count for the sender.
    probe_link_receive(fd[0], MIB, &h, &r);
    CHECK(r.end == ProbeLinkEnd_Closed && !r.intact);
    close(fd[0]);
    pair(fd);
    close(fd[1]);
    probe_link_send(fd[0], 1024, 1000000, &h, &r);
    CHECK((r.end == ProbeLinkEnd_Closed || r.end == ProbeLinkEnd_Error) && !probe_link_measured(&r));
    close(fd[0]);

    // Bytes that are not ours: counted, never given a rate; more than agreed: refused.
    char junk[4096];
    memset(junk, 'x', sizeof(junk));
    pair(fd);
    CHECK(send(fd[1], junk, sizeof(junk), 0) == (ssize_t)sizeof(junk));
    shutdown(fd[1], SHUT_WR);
    probe_link_receive(fd[0], MIB, &h, &r);
    CHECK(r.bytes == sizeof(junk) && !r.intact && !probe_link_measured(&r) && probe_link_rate(&r) == 0);
    close(fd[0]);
    close(fd[1]);
    pair(fd);
    CHECK(send(fd[1], junk, sizeof(junk), 0) == (ssize_t)sizeof(junk));
    probe_link_receive(fd[0], 100, &h, &r);
    CHECK(r.end == ProbeLinkEnd_Closed && !r.intact);
    close(fd[0]);
    close(fd[1]);

    // A first line that is not ours.
    unsigned     round = 0;
    ProbeLinkDir dir   = ProbeLinkDir_ToJoiner;
    pair(fd);
    CHECK(send(fd[1], junk, sizeof(junk), 0) == (ssize_t)sizeof(junk));
    CHECK(probe_link_hello_read(fd[0], &round, &dir, &h) == ProbeLinkEnd_Closed);
    close(fd[0]);
    close(fd[1]);
}

// ---- the words ----

static void test_words(void)
{
    ProbeLinkResult r = {.end = ProbeLinkEnd_Done, .bytes = 268435456u, .ms = 12000, .intact = true};
    CHECK(probe_link_rate(&r) == 224);   // 22.4 MB/s
    r.ms = 0;
    CHECK(probe_link_rate(&r) == 0);
    for (int e = ProbeLinkEnd_Done; e <= ProbeLinkEnd_Stopped; e++) CHECK(strcmp(probe_link_end_name((ProbeLinkEnd)e), "?") != 0);
    CHECK(probe_link_hint(0xC2CB) && probe_link_hint(0x2ECB) && !probe_link_hint(0) && !probe_link_hint(0x415));

    char out[44];   // PROBE_RESULT_MAX
    ProbeLinkRoundResult rounds[ProbeLinkRound_Count];
    memset(rounds, 0, sizeof(rounds));
    probe_link_summary(rounds, ProbeLinkRound_Count, out, sizeof(out));
    CHECK(!strcmp(out, "NO-LINK"));
    r.ms = 12000;
    rounds[0] = (ProbeLinkRoundResult){true, 6, {r, r}};
    rounds[0].way[1].ms = 52634;
    probe_link_summary(rounds, ProbeLinkRound_Count, out, sizeof(out));
    CHECK(!strcmp(out, "ch 6 22.4/5.1 MB/s"));
    rounds[1] = (ProbeLinkRoundResult){true, 36, {r, {.end = ProbeLinkEnd_Stalled}}};
    probe_link_summary(rounds, ProbeLinkRound_Count, out, sizeof(out));
    CHECK(!strcmp(out, "ch 6 22.4/5.1, ch 36 22.4/- MB/s"));
    rounds[1].way[1] = rounds[1].way[0] = (ProbeLinkResult){.end = ProbeLinkEnd_Done, .bytes = 268435456u, .ms = 2400, .intact = true};
    rounds[0].way[0] = rounds[0].way[1] = rounds[1].way[0];
    CHECK(probe_link_summary(rounds, ProbeLinkRound_Count, out, sizeof(out)) < sizeof(out) - 1);   // the longest fits
    CHECK(probe_link_summary(rounds, ProbeLinkRound_Count, out, 8) == 7 && strlen(out) == 7);
}

int main(void)
{
    test_gate();
    test_advert();
    test_transfer(ProbeLinkDir_ToJoiner, 16 * MIB + 12345, 60000, ProbeLinkEnd_Done);
    test_transfer(ProbeLinkDir_ToOpener, 16 * MIB + 12345, 60000, ProbeLinkEnd_Done);
    test_transfer(ProbeLinkDir_ToJoiner, 1ULL << 40, 300, ProbeLinkEnd_TimeLimit);
    test_transfer(ProbeLinkDir_ToOpener, 1ULL << 40, 300, ProbeLinkEnd_TimeLimit);
    test_failures();
    test_words();
    return CHECK_DONE("probe_link");
}
