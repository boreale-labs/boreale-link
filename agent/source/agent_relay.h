// agent_relay — the bl:link service's side that does not touch the console:
// the sessions of the homebrews that relay through the agent, what they ask
// it to publish, and the orders it hands back. The IPC thread (agent_ipc.c)
// parses a request and calls agent_relay_dispatch() with the shared lock
// held; the main loop takes the publications and delivers the orders the
// broker brings, under the same lock. No libnx: host-tested
// (tests/agent_relay). The rules of what a module may publish are
// boreale-link's bl_relay; who may relay at all is agent_access's.
//
// One session per module, a few at a time. A document asked for twice
// before the main loop took it replaces the first (the newest state wins).
// The relay moves bytes and adds no right to the agent.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "agent_access.h"
#include "agent_core.h"
#include "bl_app.h"
#include "bl_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AGENT_RELAY_SESSIONS 2
#define AGENT_RELAY_OUTBOX   BL_RELAY_OUTBOX
#define AGENT_RELAY_RATES    4    // modules whose publishing rate is kept, open or not
#define AGENT_RELAY_HOLDS    4    // waiting backups held by their apps
#define AGENT_HOMEBREW_MAX   129  // a homebrew's id, with its NUL (outbox.h's)

// The activity file is written again when what it says is this old, and at a
// session's end when it is this old (bl_activities_note).
#define AGENT_ACTIVITY_GAP_S       3600
#define AGENT_ACTIVITY_CLOSE_GAP_S 60

// The journal's lines about the apps: every exchange through bl:link, with
// what was said and what became of it. Those waiting to be written, the ones
// remembered to say an identical one once a minute, and how many a minute:
// the documents and orders apart from the rest, so that an app that publishes
// without stopping cannot crowd out an opening or a refusal.
#define AGENT_RELAY_EVENTS          32
#define AGENT_RELAY_SAID            24
#define AGENT_RELAY_REPEAT_MS       60000ULL
#define AGENT_RELAY_LINES_PER_MIN   30
#define AGENT_RELAY_TRAFFIC_PER_MIN 60
#define AGENT_RELAY_LINE_MAX        220
#define AGENT_RELAY_SECRET_MAX      129   // the broker password's room (link.conf's)

typedef struct {
    bool     traffic;                    // a document or an order
    uint32_t key;                        // 0: always said
    uint32_t content;                    // of what was sent, which the text may not show
    char     text[AGENT_RELAY_LINE_MAX];
} AgentRelayEvent;

typedef struct {
    uint32_t key, text, repeats;
    uint64_t at;                         // 0: free
} AgentRelaySaid;

// The wire structures (BlRelayHello, BlRelayHelloReply, BlRelayStatus) are
// boreale-link's bl_relay.h, the same text the homebrews' client compiles.

typedef struct {
    bool     used, retained;
    uint16_t sub_len;
    size_t   len;
    char     sub[BL_RELAY_SUB_MAX];
    char     payload[BL_RELAY_PAYLOAD_MAX];
} AgentRelayOut;

typedef struct {
    bool          open;
    char          module[BL_APP_MODULE_MAX];
    char          version[AGENT_VERSION_MAX];
    char          name[BL_APP_NAME_MAX];   // Open's, "" none
    uint16_t      protocol;
    uint32_t      features;                // Open's (Hello: orders and retained documents)
    uint32_t      owner;                   // the IPC session that opened it (AgentCall.session)
    char          identity[BL_IDENTITY_MAX];
    bool          may_publish, may_orders;
    bool          by_grant;                // admitted by the parent's decision
    BlRelayQueue  orders;
    uint32_t      published, taken;        // for the journal's last line
    AgentRelayOut out[AGENT_RELAY_OUTBOX];
} AgentRelaySession;

typedef struct {
    uint32_t session;   // 0: free
    char     homebrew[AGENT_HOMEBREW_MAX];
} AgentRelayHold;

// What a module may still send now: BL_RELAY_PUBLISH_PER_S a second, kept by
// name so that closing and opening again gives nothing back.
typedef struct {
    char     module[BL_APP_MODULE_MAX];
    uint32_t left;       // in thousandths of a publication
    uint64_t at;         // when `left` was counted
} AgentRelayRate;

// What the core asks of the console side, with the shared lock held: both
// answer from what was read before, never from the card or with a line in the
// journal (which takes that lock).
typedef struct {
    void *ctx;
    AgentRegistry (*registry)(void *ctx, const char *module);
    int64_t (*time)(void *ctx);   // epoch seconds, 0 not known
} AgentRelayHost;

typedef struct {
    const AgentRelayHost *host;   // NULL: no registry, no clock, the grants as set
    AgentAccess       access;
    AgentRelaySession sessions[AGENT_RELAY_SESSIONS];
    AgentRelayRate    rates[AGENT_RELAY_RATES];
    AgentRelayHold    holds[AGENT_RELAY_HOLDS];
    char              sending[AGENT_HOMEBREW_MAX];   // the box the agent is at ("" none)
    bool              backups;    // the agent sends waiting backups: false, the holds are unknown commands
    char              console_id[SYNC_ID_LEN + 1];
    bool              online;     // written by the main loop
    bool              guarded;    // and this: the broker is public without TLS (sync_engine_guarded)
    uint32_t          order_ttl_min;   // and this: how long a retained order waits for its app (0: a day)
    bool              leaving;    // a manager asked it to leave the broker (BlRelayCmd_Shutdown), until Resume or BL_RELAY_LEAVE_MS
    uint64_t          leaving_at; // when the main loop saw it, 0 before
    char              version[BL_RELAY_VERSION_MAX];   // the agent's, for Info
    AgentRelayEvent   events[AGENT_RELAY_EVENTS];      // oldest first
    size_t            n_events;
    AgentRelaySaid    said[AGENT_RELAY_SAID];
    uint64_t          minute_at;                       // the lines of this minute
    uint32_t          minute_lines, minute_traffic;
    uint32_t          left_out;                        // lines not said, told at the next minute
    char              secret[AGENT_RELAY_SECRET_MAX];  // never written: the broker password
} AgentRelay;

void agent_relay_init(AgentRelay *r);
// The main loop: the console's id and whether the broker connection is up.
void agent_relay_set_link(AgentRelay *r, const char *console_id, bool online);

// The agent's own version, said by Info.
void agent_relay_set_version(AgentRelay *r, const char *version);
// Whether a manager asked the agent to leave the broker and has not undone it: the
// main loop stays offline. A manager stops it within seconds: one that did not
// after BL_RELAY_LEAVE_MS crashed, and is not waited for.
bool agent_relay_leaving(AgentRelay *r, uint64_t now_ms);

// A bl:link request on session `*slot` (-1: none yet; Hello or Open sets it). The
// publication buffer is: one byte of flags (bit 0: retained), the topic
// below the module's level, a NUL, then the payload; an order comes back in
// the same shape, in the output buffer, with its length (0: none waiting) in
// the reply as a u32. The control commands (Info, Shutdown, Resume) need no
// session: they work on a fresh one that said no Hello. Returns 0 or an AGENT_RC_*.
uint32_t agent_relay_dispatch(AgentRelay *r, int *slot, uint32_t cmd, AgentCall *c);
// The session ended (Close, exit or crash): its orders and publications go.
// `owner`: the IPC session's number, so that one revoked cannot end the next
// homebrew's in the same place.
void agent_relay_closed(AgentRelay *r, int slot, uint32_t owner);
// The module a Hello or an Open asks for, so that its files are read before
// the request is dispatched. False: another command, or no valid name.
bool agent_relay_asks(uint32_t cmd, const AgentCall *c, char module[BL_APP_MODULE_MAX]);
// The console side's dispatch (main.c): reads what Hello and Open need, then
// agent_relay_dispatch() under the shared lock. The IPC thread calls it.
uint32_t agent_relay_serve(int *slot, uint32_t cmd, AgentCall *c);
// The main loop, when the grants may have changed: ends the sessions that are
// no longer allowed, gives the others their rights and drops the requests
// that were answered.
void agent_relay_apply(AgentRelay *r);

// The broker password, so that a document or an order holding it is not
// written. "" or NULL: none.
void agent_relay_set_secret(AgentRelay *r, const char *password);

// The next journal line about an app, at Info, `app=<module> …`: openings,
// refusals and endings, each document it publishes and each order it gets,
// with their content and what became of them, and the rights the parent
// changed. The name is the module, which the screen looks for. No text of a
// content is written, whatever its field is called: a JSON document shows its
// member names, numbers, true, false and null (strings as "…"), another
// content only a number, a time or an order's word. One that holds, or names,
// a password, a token or a key is not written at all. An identical line is said once a minute and the lines of a
// minute are bounded. False: none waiting.
bool agent_relay_take_line(AgentRelay *r, uint64_t now_ms, char line[AGENT_RELAY_LINE_MAX]);

// A session of any kind ended: the boxes it held are the agent's again.
void agent_relay_unhold(AgentRelay *r, uint32_t session);
// The agent's side of the waiting backups (agent_outbox.c): it begins on one
// only when no session holds it, and ends before a hold is told it is free.
bool agent_relay_send_begin(AgentRelay *r, const char *homebrew);
void agent_relay_send_end(AgentRelay *r);
bool agent_relay_held(const AgentRelay *r, const char *homebrew);

// The main loop's side. Moves a waiting publication into `topic` (`<module>/<sub>`, to append to the
// base) and `payload`; false when none is waiting, when those waiting are of
// modules that sent their share for this second, or when a buffer is too small
// (the publication is kept).
bool agent_relay_take_publish(AgentRelay *r, uint64_t now_ms, char *topic, size_t topic_cap, void *payload, size_t payload_cap,
                              size_t *payload_len, bool *retained);
// One taken that the connection was lost on: waits again. False: the session
// is gone or full, or a newer one waits on that topic.
bool agent_relay_put_back(AgentRelay *r, const char *topic, const void *payload, size_t len, bool retained);
// An order the broker brought on `<module>/<sub>` (below the base): handed to
// the session of that module. A retained one waited for it: it is handed only
// with a `ts` younger than the order delay, and never once taken. False: no
// such session, or not handed (full, too old, already taken, emptied).
bool agent_relay_deliver(AgentRelay *r, const char *rel_topic, const void *payload, size_t len, bool retained);
// The next order topic whose retained copy is to be emptied, at or after
// `*at`: one its app took, or refused for good. False: none. Then
// agent_access_emptied().
bool agent_relay_to_empty(const AgentRelay *r, size_t *at, char *module, size_t module_cap, char *sub, size_t sub_cap);
// Which session holds place `i` (its IPC session's number), 0: none.
uint32_t agent_relay_session_at(const AgentRelay *r, int i);
// The module (and its homebrew's version, when `version` is not NULL) of the
// open session in place `i` (0 to AGENT_RELAY_SESSIONS - 1). False: none there.
bool agent_relay_module_at(const AgentRelay *r, int i, char *module, size_t cap, char *version, size_t version_cap);
// Whether a session of `module` is open (to say so in `capabilities`).
bool agent_relay_is_open(const AgentRelay *r, const char *module);

#ifdef __cplusplus
}
#endif
