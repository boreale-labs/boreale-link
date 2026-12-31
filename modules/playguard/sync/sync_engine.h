// sync_engine — the remote link's PlayGuard side, shared by PlayGuard and the
// agent sysmodule: on the broker session (link/bl_session: the connection,
// the last will "offline", the retries), subscribes to the orders, publishes
// the state, today's activity and Home Assistant's discovery, and hands each
// order to the host, which carries it out on the console. Single-threaded and allocation-free: the host owns one SyncEngine
// (about 40 KiB) and calls sync_engine_step() in a loop.
//
// An order's life: received on `<base>/<entity>/set` (retained by whoever
// sent it, so it waits on the broker while the console sleeps) -> parsed ->
// refused at once (unknown, out of range, policy, remote_timer_writes) or
// handed to the host -> an `event` says applied or why not -> the retained
// order is cleared (an empty retained publish), so it is used once -> the
// state is published again. Several limit orders arriving together (Home
// Assistant's sliders) are merged into one write after a short pause.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "bl_kv.h"
#include "bl_session.h"
#include "sync_apply.h"
#include "sync_ask.h"
#include "sync_conf.h"
#include "sync_discovery.h"
#include "sync_exec.h"
#include "sync_group.h"
#include "sync_people.h"
#include "sync_notice.h"
#include "sync_relay.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_QUEUE_MAX       16
#define SYNC_RX_SIZE         BL_RX_SIZE
#define SYNC_SCRATCH_SIZE    32768   // the discovery: 18.5 KiB with every entity
#define SYNC_LIMIT_SETTLE_MS 1500
#define SYNC_KEEPALIVE_S     BL_KEEPALIVE_S
// The integration's document on <base>/integration: larger ones are dropped.
#define SYNC_INTEGRATION_MAX 512

typedef enum {
    SyncLink_Off = BlLink_Off,               // disabled, or not configured
    SyncLink_Waiting = BlLink_Waiting,       // waiting before the next attempt
    SyncLink_Connecting = BlLink_Connecting,
    SyncLink_Online = BlLink_Online,
} SyncLinkState;

typedef struct {
    SyncLinkState state;
    uint8_t       protocol;           // MQTT_V5 or MQTT_V311 once connected (the last one), 0 never
    char          error[128];         // the last failure ("" none)
    uint64_t      online_since_ms;
    uint64_t      last_publish_ms;
    uint64_t      next_attempt_ms;
    uint32_t      connects, publishes, orders, rejected, dropped;
    char          last_result[SYNC_ENTITY_MAX + 40];   // "limit_mon: applied"
} SyncStatus;

// What another console published (SyncHost.peer).
typedef enum {
    SyncPeerDoc_Group,          // its group card
    SyncPeerDoc_State,          // its state document
    SyncPeerDoc_Availability,   // "online" or "offline"
    // The play time the linked consoles give each other (sync_group_activity.h).
    SyncPeerDoc_Activity,       // today's activity
    SyncPeerDoc_Day,            // a finished day (`activity/<date>`)
    SyncPeerDoc_Names,          // its names table
    SyncPeerDoc_Want,           // its request for this console's history (`<this console>/want`)
    SyncPeerDoc_Days,           // its answer to this console's request (`<this console>/days`)
    SyncPeerDoc_People,         // its table of who plays (sync_people.h)
} SyncPeerDoc;

typedef struct {
    void *ctx;
    // The state document (sync_state_build). 0: nothing to publish now.
    size_t (*state)(void *ctx, char *out, size_t cap);
    // Today's activity (sync_activity_build). 0: none now. May be NULL.
    size_t (*activity)(void *ctx, char *out, size_t cap);
    // An order for the console. true: `out` is final. false: the host took it
    // (another thread, PlayGuard through the agent) and calls
    // sync_engine_order_done(id, …) later.
    bool (*order)(void *ctx, uint32_t id, const SyncIntent *intent, const char *entity, const char *payload,
                  bool retained, SyncOutcome *out);
    // Export a diagnostic report: saves it and returns its text (published
    // when publish_report is on). 0: failed. NULL: the order goes to
    // `order` instead (the host writes the report and publishes it itself).
    size_t (*report)(void *ctx, char *out, size_t cap);
    // The saved profiles, for the discovery's select. May be NULL.
    size_t (*profiles)(void *ctx, char (*names)[SYNC_PROFILE_MAX], size_t max);
    // An order changed the settings (ha_discovery): save them. May be NULL.
    void (*conf_changed)(void *ctx, const SyncConf *conf);
    // PlayGuard's read-only mode. May be NULL (never read-only).
    bool (*read_only)(void *ctx);
    // The console's user clock, POSIX seconds (events' ts).
    uint64_t (*now_posix)(void *ctx);
    // One line for the log. May be NULL.
    void (*log)(void *ctx, const char *line);
    // The Home Assistant integration's document, retained on <base>/integration
    // ({"schema":1,"version":"0.2.0","homeassistant":"2026.10.1"}), as it came:
    // at each connection and when the integration changes it; len 0 when it
    // was cleared (the integration removed). Not NUL-terminated, at most
    // SYNC_INTEGRATION_MAX bytes. May be NULL.
    void (*integration)(void *ctx, const char *doc, size_t len);
    // The system document (sync_system_build), published with the state.
    // 0: nothing now. May be NULL.
    size_t (*system)(void *ctx, char *out, size_t cap);
    // What the console is (model, system), for the discovery's device; read
    // again with each system document, the discovery following a change. May
    // be NULL (unknown).
    void (*device)(void *ctx, SyncDevice *out);
    // The notices document (sync_notices_build): every Boréale homebrew's
    // shared bell, published with the state when it changed, and at each
    // connection. 0: nothing now. May be NULL.
    size_t (*notices)(void *ctx, char *out, size_t cap);
    // An order for another homebrew's module, relayed through this engine:
    // `rel` is the topic below the base (`<module>/<sub>`, ending in "/set"),
    // never one of PlayGuard's own. The host hands it on (boreale-link's
    // bl_relay decides whether the module may relay). May be NULL: nothing
    // of the kind is subscribed to.
    void (*relay)(void *ctx, const char *rel, const void *payload, size_t len, bool retained);
    // This console's group card (sync_group_card_build), retained on
    // `<base>/playguard/group` and published with the state when it changed.
    // 0: nothing now. May be NULL: no card, and the other consoles are not
    // listened to.
    size_t (*group)(void *ctx, char *out, size_t cap);
    // What another console of the same broker published: `console` is its id,
    // `payload` as it came (not NUL-terminated; len 0: cleared). Its card comes
    // for every console; its state, its availability, its play time and what
    // it asks or answers this console only for the ones followed
    // (sync_engine_group_follow). May be NULL.
    void (*peer)(void *ctx, const char *console, SyncPeerDoc what, const char *payload, size_t len);
    // The play time the linked consoles share, as this console works it out
    // (sync_common_build), retained on `<base>/playguard/common` and published
    // with the state when it changed. 0: nothing now. May be NULL: no document.
    size_t (*common)(void *ctx, char *out, size_t cap);
    // The table of who plays on the linked consoles (sync_people.h), retained
    // on `<base>/playguard/people`. 0: there is none, and the topic is
    // cleared. May be NULL: the topic is left alone.
    size_t (*people)(void *ctx, char *out, size_t cap);
    // Today, "YYYY-MM-DD" local ("" unknown): a time request does not outlive
    // its day. May be NULL.
    void (*today)(void *ctx, char out[11]);
} SyncHost;

#define SYNC_RELAY_MODULES    4
#define SYNC_RELAY_MODULE_MAX 33   // boreale-link's BL_APP_MODULE_MAX

typedef struct {
    char     entity[SYNC_ENTITY_MAX];
    char     payload[SYNC_PAYLOAD_MAX];
    bool     retained;
    uint32_t id;          // 0: free slot
    uint32_t group;       // the order whose console call carries this one
    bool     in_flight;
    uint64_t received_ms;
    int64_t  ts;          // POSIX seconds the sender stamped on it (its envelope), 0 none
    bool     bad_envelope;  // its envelope could not be read: refused at the next turn
} SyncQueued;

// An order done whose clearing the broker has not confirmed (its echo).
typedef struct {
    char     entity[SYNC_ENTITY_MAX];   // "": free slot
    uint32_t hash;        // entity + payload
    int64_t  ts;          // the sender's stamp, 0 none
    uint32_t connection;  // the one the clear was last sent on (status.connects)
    bool     back;        // it came back: to be cleared again
} SyncDone;

typedef struct {
    SyncConf    conf;
    SyncHost    host;
    BlSession   session;         // the broker: connection, last will, retries
    uint64_t  (*now_ms)(void);
    const char *source;          // "agent" or "app"
    const char *sw_version;
    char        base[96];        // <prefix>/<id>
    char        client_id[24];

    bool        want_state, want_activity, want_discovery, want_names, want_online;
    bool        want_clear;      // the documents of what is not published, cleared
    bool        want_capabilities;
    bool        no_module;       // PlayGuard's module is off (sync_engine_set_module): the console's own documents only
    uint32_t    notices_hash;    // the notices document last published (0: publish the next one)
    // The state and system documents last published: the hash and when. An
    // identical one is not sent again before STATE_REPUBLISH_MS (0: publish the next one).
    uint32_t    state_hash, system_hash;
    uint64_t    state_pub_ms, system_pub_ms;
    uint64_t    next_state_ms, next_activity_ms;
    bool        discovery_published;
    SyncDevice  device;          // as the last discovery said it

    SyncQueued  queue[SYNC_QUEUE_MAX];
    uint32_t    next_id;
    // Orders already reported as waiting (no new event when the broker
    // resends them): entity + payload hash.
    uint32_t    waiting[SYNC_QUEUE_MAX];
    // Orders done, until the broker says they are cleared: one that comes back
    // at the next connection (the clear was lost with the last one) is cleared
    // again, not carried out again.
    SyncDone    done[SYNC_QUEUE_MAX];
    size_t      next_done;       // the slot given up when none is free
    uint32_t    done_changes;    // counts the changes of `done`, for the host to save it
    uint64_t    connected_ms;
    // Asked at each connection without TLS: 0 the broker is outside the local
    // network (conf.guarded), 1 or -1 not. NULL: bl_net_io_local.
    int       (*broker_local)(const BlIo *io);
    // Orders the full queue could not take: asked again once it is empty, when
    // some were cleared since (else the same ones would come back for ever).
    bool        more_orders, more_room;

    // What the console did on its own (sync_watch), published after the state.
    SyncNotice  notices[SYNC_NOTICE_MAX];
    size_t      n_notices;

    // The modules of other homebrews whose orders are subscribed to (relay).
    char        relay_modules[SYNC_RELAY_MODULES][SYNC_RELAY_MODULE_MAX];
    char        relay_versions[SYNC_RELAY_MODULES][SYNC_VERSION_MAX];
    bool        relay_open[SYNC_RELAY_MODULES];   // its session is open: it is in `capabilities`
    unsigned    relay_sessions[SYNC_RELAY_MODULES];
    size_t      n_relay_modules;

    // Set by a host that hands PlayGuard the orders for the group to confirm
    // (the agent): told in `capabilities`.
    bool        group_confirm;

    // The group: this console's card as last published, and the linked
    // consoles whose state and availability are subscribed to.
    uint32_t    group_hash;
    uint64_t    group_pub_ms;
    uint32_t    common_hash;
    uint64_t    common_pub_ms;
    uint32_t    people_hash;
    uint64_t    people_pub_ms;
    char        followed[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
    size_t      n_followed;

    // The child's time request, the host's to keep (sync_engine_set_ask);
    // NULL: this host takes no time request.
    SyncAsk    *ask;
    uint32_t    ask_hash, ask_seen;
    uint64_t    ask_pub_ms;
    uint32_t    answering;       // the order whose answer the host is carrying out, 0 none
    bool        ask_on;          // `time_requests` as last seen: turned off, the document is cleared

    SyncStatus  status;
    char        profiles[16][SYNC_PROFILE_MAX];
    char        scratch[SYNC_SCRATCH_SIZE];
    char        line[320];
} SyncEngine;

void sync_engine_init(SyncEngine *e, const SyncConf *conf, BlIo io, const SyncHost *host, uint64_t (*now_ms)(void),
                      const char *source, const char *sw_version);
// New settings: reconnects when the broker or the identity changed, else
// publishes the discovery again.
void sync_engine_reconfigure(SyncEngine *e, const SyncConf *conf);
// One turn: connects when due, handles orders, publishes what is due, then
// waits for the broker for up to `max_wait_ms`. Returns how long the caller
// may sleep before the next turn (0: call again now).
int  sync_engine_step(SyncEngine *e, int max_wait_ms);
// Publish everything again at the next turn (Sync now, Home Assistant restarted).
void sync_engine_sync_now(SyncEngine *e);
void sync_engine_state_changed(SyncEngine *e);       // the state, at the next turn
void sync_engine_activity_changed(SyncEngine *e);    // today's activity, at the next turn
void sync_engine_discovery_changed(SyncEngine *e);   // the profiles changed
// Where the time request is kept (sync_ask.h): the host reads it from its file
// before, and writes it back when `ask->changes` moved.
void sync_engine_set_ask(SyncEngine *e, SyncAsk *ask);
// The child asks for `minutes` more (`limited_today`: today has a limit).
// SyncAskBlock_None: made, published with its event at the next turn; else why
// not, and nothing changes.
SyncAskBlock sync_engine_ask(SyncEngine *e, uint16_t minutes, bool limited_today);
// Why a request cannot be made now (the button's words).
SyncAskBlock sync_engine_ask_blocker(SyncEngine *e, bool limited_today);
// Extra time given on the console itself: a waiting request is granted. (The
// orders that give extra time do it by themselves.)
void sync_engine_time_given(SyncEngine *e, uint16_t minutes);
// Whether `entity` is extra time the parent approved beforehand (the answer
// to a time request): a host carries it out without asking, unless the order's
// `confirm` says to (a public broker without TLS).
bool sync_engine_order_approved(const char *entity);
// The outcome of an order the host took (SyncHost.order returned false).
void sync_engine_order_done(SyncEngine *e, uint32_t id, const SyncOutcome *out);
// The host gives back an order it took and did not carry out: it is handled
// again at the next turn, retained or not.
void sync_engine_order_requeue(SyncEngine *e, uint32_t id);
// Asks the broker for the retained orders again (re-subscribing resends
// them): the orders kept waiting for PlayGuard come back.
void sync_engine_replay_orders(SyncEngine *e);
// Publishes `<base>/<sub>` (retained or not). 0 or negative.
// Whether PlayGuard's module runs (the default). An agent without PlayGuard
// turns it off: it then publishes the console's own documents (`system`,
// `notices`, `capabilities`, the relayed homebrews') but neither PlayGuard's
// state, activity and discovery, nor does it subscribe to or act on its
// orders, and `capabilities` does not list it. Turned on again, everything is
// published again and the orders kept by the broker come back. Cheap when
// nothing changed.
void sync_engine_set_module(SyncEngine *e, bool on);
// The homebrews that relay through the agent whose session is open now
// (`open`, `n_open` of them; the module's name and its version): each one's
// orders are subscribed to (`<base>/<module>/+/set`, now when connected and at
// each connection; the subscription stays when the session ends), and
// `capabilities` lists exactly these, published again when the set or a
// version changed. PlayGuard's own module, an unusable name or no room for one
// more leaves that module out. Called each turn, cheap when nothing changed.
void sync_engine_relay_sync(SyncEngine *e, const SyncRelayModule *open, size_t n_open);
// The delay a one-shot order waits for its console, in minutes (0: none).
uint32_t sync_engine_order_ttl(const SyncEngine *e);
// The consoles linked to this one (sync_group_followed), `n` of them: the state
// and the availability of each are subscribed to (now when connected, and at
// each connection) and come through SyncHost.peer; every console's card does
// whoever is followed. A console no longer followed is not listened to from
// the next connection on. The filters are optional: a broker whose access
// list refuses them keeps the link, and the group sees nobody. Called each
// turn, cheap when nothing changed.
void sync_engine_group_follow(SyncEngine *e, const char (*ids)[SYNC_ID_LEN + 1], size_t n);
// The card changed (group.json was written): published at the next turn.
void sync_engine_group_changed(SyncEngine *e);
// The table of who plays changed (SyncHost.people): published at the next turn.
void sync_engine_people_changed(SyncEngine *e);
// The common time changed (SyncHost.common): published at the next turn.
void sync_engine_common_changed(SyncEngine *e);
// Publishes `<base>/<rel>` for another homebrew's module (`rel` is
// `<module>/<sub>`, already checked by the relay). PlayGuard's own level and
// the console's are refused: -1.
int  sync_engine_publish_relay(SyncEngine *e, const char *rel, const void *payload, size_t len, bool retained);
int  sync_engine_publish(SyncEngine *e, const char *sub, const char *payload, size_t len, bool retained);
// Publishes `<base>/<sub>`, `len` bytes that `read` gives a piece at a time
// (into the engine's scratch: a file sent without holding it whole). A read
// that fails or comes short closes the connection, the packet cannot be
// finished: the next step connects again. 0 or negative.
typedef BlReadFn SyncReadFn;
int  sync_engine_publish_stream(SyncEngine *e, const char *sub, size_t len, bool retained, SyncReadFn read, void *ctx);
// An event (`event_type`, optional entity) on `<base>/event`.
void sync_engine_event(SyncEngine *e, const char *event_type, const char *entity);
// What the console did on its own (sync_watch_step), published on
// `<base>/event` after the state document; dropped while offline (events
// are not retained: a consumer that was away misses them).
void sync_engine_notices(SyncEngine *e, const SyncNotice *n, size_t count);
// "offline", DISCONNECT, closed. sync_engine_step() reconnects later unless
// the settings turn the link off.
// The broker is reached without TLS outside the local network, as judged at
// this connection (or the last one). Then: sync_conf_policy() takes "auto" as
// "ask", which the host's `order` follows; the linked consoles' documents are
// not taken (nobody can confirm them); a stamped order done is not taken again
// before it expires, and one-shot orders expire even with order_ttl_min 0.
bool sync_engine_guarded(const SyncEngine *e);

void sync_engine_stop(SyncEngine *e);
// An engine stopped before starts again, with these settings and this stream:
// unlike sync_engine_init(), the orders the host still holds keep their ids,
// and those done are not forgotten.
void sync_engine_restart(SyncEngine *e, const SyncConf *conf, BlIo io);

// The orders done that the broker may still hold, for the host to keep over a
// restart of the console (else one whose clearing was lost is carried out
// again): `schema=1`, then one `done=<entity> <hash> <stamp>` line each. Read
// after sync_engine_init(), written when `done_changes` moved. `f` carries the
// file's schema and unknown lines from the read to the write, which gives 0
// for a newer file: it is left as it is. SYNC_DONE_TEXT_MAX holds it all.
#define SYNC_DONE_SCHEMA   1u
#define SYNC_DONE_TEXT_MAX 1536
void   sync_engine_done_parse(SyncEngine *e, BlKvFile *f, const char *text, size_t len);
size_t sync_engine_done_write(const SyncEngine *e, const BlKvFile *f, char *out, size_t cap);
bool sync_engine_online(const SyncEngine *e);
const SyncStatus *sync_engine_status(const SyncEngine *e);
size_t sync_engine_pending(const SyncEngine *e);

#ifdef __cplusplus
}
#endif
