// probe_link — the half of the direct-link trials (T22, T23) that knows no
// console: what the opening console announces, the few bytes that frame a
// transfer, the timed transfer itself over a TCP socket, the parental rule and
// the verdict. POSIX sockets only, so the host tests run both ends over the
// loopback; probe_ldn.c opens the wireless network and calls this.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROBE_LINK_SCHEMA 1u
#define PROBE_LINK_BYTES  (256ULL * 1024ULL * 1024ULL)   // one transfer
#define PROBE_LINK_BLOCK  (256u * 1024u)                 // what one send or recv is given

// ---- the parental rule ----

// The direct link is a way to communicate with others: it is refused when the
// parental controls restrict that. The setting (pctl 1035) decides; the
// system's own answer (pctl 1018), whose meaning for a homebrew is not known,
// decides only when the setting could not be read. Neither read: refused.
typedef enum {
    ProbeLinkGate_Allowed = 0,
    ProbeLinkGate_Restricted,
    ProbeLinkGate_Unknown,
} ProbeLinkGate;

ProbeLinkGate probe_link_gate(bool setting_read, bool setting_restricted, bool answer_read, bool answer_available);

// ---- the rounds ----

// Two networks one after the other: the channel the system picks, then 5 GHz.
typedef enum {
    ProbeLinkRound_Default = 0,
    ProbeLinkRound_5GHz,
    ProbeLinkRound_Count,
} ProbeLinkRound;

#define PROBE_LINK_5GHZ_CHANNEL 36

const char *probe_link_round_name(unsigned round);   // "default channel", "5 GHz"

// What the opening console puts in the network's announcement, so the other one
// tells it from a game's and knows the round: no name, no identifier.
#define PROBE_LINK_ADVERT_SIZE 8
void probe_link_advert(uint8_t out[PROBE_LINK_ADVERT_SIZE], unsigned round);
// The round announced; -1 when it is not ours, of a newer schema or unknown.
int  probe_link_advert_round(const uint8_t *data, size_t size);

// ---- one transfer ----

// The joining console opens one connection per direction and says which one it is.
typedef enum {
    ProbeLinkDir_ToJoiner = 0,   // the opening console sends
    ProbeLinkDir_ToOpener,       // the joining console sends
    ProbeLinkDir_Count,
} ProbeLinkDir;

typedef enum {
    ProbeLinkEnd_Done = 0,   // everything went through
    ProbeLinkEnd_TimeLimit,  // ended before the whole size, by the time limit as a rule: the rate still counts
    ProbeLinkEnd_Stalled,    // nothing moved for PROBE_LINK_STALL_MS
    ProbeLinkEnd_Closed,     // the other side went away, or did not speak our format
    ProbeLinkEnd_Error,      // a socket call failed (`error` is its errno)
    ProbeLinkEnd_Stopped,    // the person skipped, or the system asked to close
} ProbeLinkEnd;

#define PROBE_LINK_STALL_MS 10000u
#define PROBE_LINK_LIMIT_MS 120000u

typedef struct {
    ProbeLinkEnd end;
    int          error;
    uint64_t     bytes;    // as counted by the receiving side
    uint32_t     ms;       // the receiving side's time, first byte to last
    bool         intact;   // every byte received was the one expected
} ProbeLinkResult;

// How a transfer reads the time and hears that it must stop. `alive` is asked
// at least every 100 ms; `progress` (may be NULL) is called as bytes move.
typedef struct {
    uint64_t (*now_ms)(void *ctx);
    bool (*alive)(void *ctx);
    void (*progress)(void *ctx, uint64_t bytes, uint32_t ms);
    void *ctx;
} ProbeLinkHooks;

// A listening socket on `addr` (IPv4, host order), or -1 with errno set. *port
// is the port wanted, 0 for any, and gets the one obtained.
int probe_link_listen(uint32_t addr, uint16_t *port);
// The next connection, or -1: errno is ETIMEDOUT, ECANCELED (`alive` said stop) or the call's.
int probe_link_accept(int listener, uint32_t wait_ms, const ProbeLinkHooks *hooks);
// Connects, trying again while the other side is not listening yet; -1 as above.
int probe_link_connect(uint32_t addr, uint16_t port, uint32_t wait_ms, const ProbeLinkHooks *hooks);

// The joining side's first bytes on a connection, and the opening side's read of them.
ProbeLinkEnd probe_link_hello_send(int fd, unsigned round, ProbeLinkDir dir, const ProbeLinkHooks *hooks);
ProbeLinkEnd probe_link_hello_read(int fd, unsigned *round, ProbeLinkDir *dir, const ProbeLinkHooks *hooks);

// Sends `total` bytes, or what goes through in `limit_ms`, then reads what the
// other side counted. Receives until the sender ends, then says what it counted.
void probe_link_send(int fd, uint64_t total, uint32_t limit_ms, const ProbeLinkHooks *hooks, ProbeLinkResult *out);
void probe_link_receive(int fd, uint64_t total, const ProbeLinkHooks *hooks, ProbeLinkResult *out);

// ---- the words ----

const char *probe_link_end_name(ProbeLinkEnd end);
// Whether the rate means something (a whole transfer, or one cut at the time limit, intact).
bool     probe_link_measured(const ProbeLinkResult *r);
// Tenths of a megabyte (10^6 bytes) per second; 0 when nothing was measured.
unsigned probe_link_rate(const ProbeLinkResult *r);
// What a result code of ldn was seen to mean, or NULL.
const char *probe_link_hint(uint32_t rc);

typedef struct {
    bool            linked;    // the two consoles were on the same network
    int             channel;   // 0 = not read
    ProbeLinkResult way[ProbeLinkDir_Count];
} ProbeLinkRoundResult;

// The verdict for the report: "ch 6 5.1/4.8, ch 36 22.0/21.5 MB/s" (to the
// joining console / to the opening one), "-" for what was not measured, or
// "NO-LINK" when no round linked the consoles.
size_t probe_link_summary(const ProbeLinkRoundResult *rounds, size_t count, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
