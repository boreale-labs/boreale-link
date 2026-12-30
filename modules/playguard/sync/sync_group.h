// sync_group — the consoles linked to this one: the group a household's
// consoles form on the same broker, the base of what they share (a common play
// limit, then their settings). This file is the group itself: who is in it,
// how a link is asked for and confirmed, and what each console tells the
// others. What the group does with the play time is not here: the time it
// shares in a day is sync_common.h's, the play-time settings it keeps the same
// (the card's `time`) are sync_time.h's.
//
// A link is confirmed on both consoles. Each console keeps its own list of
// members in `nand/<system>/group.json` (PlayGuard writes it, behind the
// parental PIN) and publishes it, retained, on `<base>/playguard/group`: its
// *card*. Nothing is ever taken from another console's card but the proof
// that it lists this one:
//
//   - A lists B as `asked`                    -> B sees a request (its PlayGuard shows it)
//   - B accepts: lists A as `linked`, takes
//     A's group id                            -> A's agent turns B into `linked`
//   - either one unlinks or refuses: `left`   -> the other one drops its entry, then the
//                                                `left` entry goes too
//
// so a console that only sits on the broker can never push itself into a
// group. An entry is dropped only on the word of a card that was read: a
// console that is away, a card not seen yet, a card from a newer schema or a
// broker that lost its retained messages unlink nothing.
//
// The card is published even without a group (name and model only): that is
// how the consoles that can be linked are listed, and how one that was left
// learns it.
//
// group.json and the card, schema 1 (the same keys; `name` and `model` are the
// card's own). Unknown keys are skipped and kept when the file is rewritten; a
// newer schema is "no group", never an error and never written over:
//     {"schema":1,"id":"7f3a9c21","rev":4,"offline_cap_min":15,"sync":["profiles"],
//      "members":[{"id":"1a2b3c4d","state":"linked"}],
//      "name":"Living room","model":"switch2"}
//   id:        the group's, 1..16 of [0-9a-z_-], made by the console that asked first.
//   rev:       the revision of the group's own settings (the offline buffer,
//              the reserved part, the extra time, sync): the highest among the
//              linked members is taken by the others; equal revisions change
//              nothing.
//   offline_cap_min: the offline buffer, minutes 0..1440: what a console that
//              lost the others may still play of the day's limit, set aside
//              for it on the others meanwhile (sync_common.h). Absent: 15. It
//              follows `rev`.
//   reserved_min: the part of the day's limit kept for a console that never comes
//              online (it has its own fixed limit), minutes 0..1440; 0 or
//              absent: none. Follows `rev` too.
//   extra_min, extra_date: extra time for the whole group on one day, minutes
//              1..1440 and the day ("YYYY-MM-DD", as the console that gave it
//              tells it): that day the group shares that much more, counted
//              once for the group (sync_common.h). Absent, or of another
//              day: none. Follows `rev` too.
//   sync:      the further categories of settings the group keeps the same, as
//              words ([a-z0-9_-], "all" for every one); this file only carries
//              them. The play-time settings are not one of them: a group
//              always keeps those the same.
//   time:      the card's own: the play-time settings this console tells and
//              their revision (sync_time.h); null without a group, or when it
//              cannot tell them.
//   members:   the other consoles (never this one), by console id (8 hex
//              digits), each `asked`, `linked` or `left`.
//
// The agent's view for PlayGuard, `nand/<system>/sync/group_view.json`
// (schema 1, written when it changes): this console's group and every console
// seen on the broker with what it is to this one (`seen`, `request`,
// `waiting`, `linked`, `left`).
//
// Home Assistant sets the offline buffer and gives the group extra time with
// orders (sync_apply.h: `group_offline_cap`, `group_add_bonus_time`), sent to
// any one console of the group: its agent writes them here as a new revision
// (sync_group_order), and the others take it as they take PlayGuard's. What
// the group shares in a day has no order of its own: it is the day's limit,
// which the usual limit orders set on any console of the group.
//
// No allocation, no console call, no clock.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_jread.h"
#include "sync_apply.h"
#include "sync_conf.h"
#include "sync_time.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_GROUP_SCHEMA      1
#define SYNC_GROUP_VIEW_SCHEMA 1
#define SYNC_GROUP_ID_MAX      17    // with its '\0'
#define SYNC_GROUP_MEMBERS_MAX 7     // the others: a group of eight consoles
#define SYNC_GROUP_SYNC_MAX    12
#define SYNC_GROUP_WORD_MAX    24
#define SYNC_GROUP_NAME_MAX    64
#define SYNC_GROUP_MODEL_MAX   16
#define SYNC_GROUP_QUOTA_MAX   1440
#define SYNC_GROUP_EXTRA_MAX   1440  // the extra time a day may add up to
// The offline buffer when the group does not say one.
#define SYNC_GROUP_OFFLINE_CAP_DEFAULT 15
// The most group.json is rewritten to, and a card or a view built to.
#define SYNC_GROUP_FILE_MAX    2048
// The consoles of the broker kept in mind; the members always are.
#define SYNC_GROUP_PEERS_MAX   8
// The tokens a card or group.json is cut into.
#define SYNC_GROUP_TOKENS      160
// A console id as a journal may show it: its last two digits (a journal holds no id).
#define SYNC_GROUP_TAIL(id) ((id) + SYNC_ID_LEN - 2)
// The card's topic below `<base>/playguard/`.
#define SYNC_GROUP_TOPIC       "group"

typedef enum {
    SyncMember_Asked,    // this console asked for the link; the other has not answered
    SyncMember_Linked,   // both list each other
    SyncMember_Left,     // this console unlinked or refused; kept until the other one has seen it
} SyncMemberState;

const char *sync_member_state_name(SyncMemberState s);

typedef struct {
    char            id[SYNC_ID_LEN + 1];
    SyncMemberState state;
} SyncGroupMember;

typedef struct {
    bool     valid;   // a readable document of a schema this version knows
    bool     newer;   // a newer schema: nothing was read, and the file is not ours to write
    char     id[SYNC_GROUP_ID_MAX];   // "": no group
    uint32_t rev;
    bool     cap_set;                 // the group says its offline buffer (else the default)
    uint16_t offline_cap_min;         // meaningful when `cap_set`; sync_group_offline_cap() gives the one in effect
    uint16_t reserved_min;            // 0: none
    uint16_t extra_min;               // extra time for the group on `extra_date`; 0: none
    char     extra_date[11];          // "YYYY-MM-DD"; "" when `extra_min` is 0
    char     sync[SYNC_GROUP_SYNC_MAX][SYNC_GROUP_WORD_MAX];
    size_t   n_sync;
    SyncGroupMember members[SYNC_GROUP_MEMBERS_MAX];
    size_t   n_members;
    // The card's own (empty in group.json).
    char     name[SYNC_GROUP_NAME_MAX];
    char     model[SYNC_GROUP_MODEL_MAX];
    SyncTime time;                    // its play-time settings; not `set`: none told
} SyncGroup;

void sync_group_clear(SyncGroup *g);
// group.json or a card. Anything unusable (not JSON, too many tokens, a newer
// schema) leaves `valid` false and the group empty; a member this version
// cannot read (no id, an unknown state) is skipped alone.
void sync_group_parse(SyncGroup *g, const char *text, size_t len);

bool sync_group_id_ok(const char *id);        // a group id
bool sync_group_console_ok(const char *id);   // a console id: SYNC_ID_LEN lower-case hex digits
bool sync_group_word_ok(const char *word);    // a category of `sync`

const SyncGroupMember *sync_group_member(const SyncGroup *g, const char *console);
// The offline buffer in effect, minutes: the group's, or the default.
uint16_t sync_group_offline_cap(const SyncGroup *g);
// At least one member is `linked`: the group holds for this console.
bool sync_group_active(const SyncGroup *g);
// No member at all: nothing to keep, group.json goes.
bool sync_group_empty(const SyncGroup *g);

// ---- what PlayGuard does, behind the PIN (each returns whether `g` changed) ----

// Ask `console` for a link. A console without a group takes `new_id` as its
// group's id (PlayGuard makes one); one that has a group keeps it. false: a bad
// id, itself, no room, or already asked or linked.
bool sync_group_ask(SyncGroup *g, const char *self, const char *console, const char *new_id);
// Accept the request `card` (the card of `console`) carries for `self`: this
// console joins the asker's group (its id, revision and settings) and
// lists it as `linked`. false: the card does not ask, or this console is
// linked in another group (it has to leave that one first).
bool sync_group_accept(SyncGroup *g, const char *self, const char *console, const SyncGroup *card);
// Unlink `console`, take a request back, or refuse one: the entry becomes
// `left` (added when there was none) until its card shows it has seen it.
bool sync_group_leave(SyncGroup *g, const char *self, const char *console);
// The group's own settings (the offline buffer, the reserved part, the
// categories); each change is a new revision the others take. What the group
// shares in a day is the day's limit, a play-time setting (sync_time.h).
bool sync_group_set_offline_cap(SyncGroup *g, uint16_t cap_min);     // 0..SYNC_GROUP_QUOTA_MAX
bool sync_group_set_reserved(SyncGroup *g, uint16_t reserved_min);   // 0: none
bool sync_group_set_sync(SyncGroup *g, const char (*words)[SYNC_GROUP_WORD_MAX], size_t n);
// Extra time for the whole group on `today` ("YYYY-MM-DD"): added to what the
// day already has (SYNC_GROUP_EXTRA_MAX at most), another day's is replaced.
// A new revision too. false: no group, a date that is not one, 0 minutes, or
// the day is already at its most.
bool sync_group_add_extra(SyncGroup *g, const char *today, uint16_t minutes);

// Whether extra time a parent gives this console alone (add_bonus_time) is
// the group's: linked, today has a limit the group shares (`day_limit_min`,
// 1440: none), and nothing here keeps it this console's (locked: refused as on
// any console; stopped for today: this console's to lift).
bool sync_group_takes_bonus(const SyncGroup *g, uint16_t day_limit_min, bool locked, bool stopped);
// The group's extra time on `today`, minutes; 0 when it has none, when what it
// has is of another day, or when the day is not known.
uint16_t sync_group_extra(const SyncGroup *g, const char *today);
bool sync_group_date_ok(const char *date);   // "YYYY-MM-DD"

// An order for the group (sync_intent_is_group) carried out on `g`, this
// console's list as just read: the offline buffer, or extra time on `today` ("" or NULL: the day is not known). None when it is
// done, with *changed telling whether `g` is to be saved (the value it
// already had changes nothing, and makes no revision). Otherwise `g` is
// untouched:
//   NoGroup        no group here, or no linked console (an order sets nothing
//                  up: linking is the parent's, on the consoles);
//   Unsupported    group.json is of a newer schema: not ours to write;
//   ClockUnknown   extra time, and the day cannot be told;
//   OutOfRange     the day's extra time is already at its most;
//   UnknownEntity  not an order for the group.
SyncReason sync_group_order(SyncGroup *g, const SyncIntent *in, const char *today, bool *changed);

// group.json for `g`, from the file as it is (`text`, `len`; 0: none yet):
// every key and member this version does not know is kept as written. false
// (nothing in `out`) when the file is of a newer schema, when `g` is empty
// (the file is removed instead) or when `cap` is too small.
bool sync_group_rewrite(const char *text, size_t len, const SyncGroup *g, char *out, size_t cap, size_t *n);

// This console's card: `g` (NULL or not valid: no group) with its name and
// model ("" or NULL: left out) and, in a group, the play-time settings it
// tells (`time`; NULL or not set: null). 0 when it does not fit.
size_t sync_group_card_build(const SyncGroup *g, const char *name, const char *model, const SyncTime *time, char *out,
                             size_t cap);

// ---- the other consoles ----

typedef struct {
    char      id[SYNC_ID_LEN + 1];   // "": free slot
    bool      card;                  // its card was read (`group` holds it); false: nothing is known of it
    SyncGroup group;
    int8_t    online;                // 1 online, 0 offline, -1 not known (only followed for the linked ones)
    uint64_t  online_at_ms;          // since when, by this console's own uptime clock: how long a member has been lost
    // Its state document, for the linked ones: what it says of today.
    bool      state_ok;
    int64_t   state_ts;              // its clock, POSIX seconds (0 not known)
    char      local_date[11];        // "YYYY-MM-DD" or ""
    int32_t   used_min;              // timer.used_min, -1 not known
    int32_t   spent_min;             // timer.spent_raw_min (the console's own count of today), -1 not known
    int32_t   limit_today_min;       // timer.limit_today_min (1440: none), -1 not known
    int32_t   remaining_min;         // timer.remaining_min, -1 not known
    int32_t   activity_min;          // activity_today.used_min, -1 not known
    uint64_t  state_at_ms;           // when it came, by this console's own uptime clock
    bool      refused;               // it refused the link this console asked for (sync_group_peers_refused)
} SyncGroupPeer;

typedef struct {
    SyncGroupPeer peers[SYNC_GROUP_PEERS_MAX];
} SyncGroupPeers;

void sync_group_peers_clear(SyncGroupPeers *p);
const SyncGroupPeer *sync_group_peer(const SyncGroupPeers *p, const char *console);
size_t sync_group_peers_count(const SyncGroupPeers *p);

// What came from the broker for another console; each returns whether what is
// known changed (the same document again changes nothing). `mine` says which
// consoles matter when the table is full: a member is never left out for a
// stranger.
//   its card (`len` 0: cleared; unreadable or newer: as if not seen);
bool sync_group_peers_card(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console,
                           const char *text, size_t len);
//   its availability ("online" / "offline"), and when it changed;
bool sync_group_peers_availability(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console,
                                   const char *text, size_t len, uint64_t now_ms);
//   its state document (`toks`: the caller's token array, a state is larger
//   than a stack should hold). A newer schema, or one too large: not known.
bool sync_group_peers_state(SyncGroupPeers *p, const SyncGroup *mine, const char *self, const char *console, const char *text,
                            size_t len, BlJTok *toks, int n_toks, uint64_t now_ms);

// The broker is gone: who is online is not known any more (the cards stay,
// they are what was last read). Returns whether anything changed.
bool sync_group_peers_link_lost(SyncGroupPeers *p, uint64_t now_ms);

// Unlinking erases what was received: of every console `mine` is not linked
// to, the state and the availability are forgotten (its card stays, it is how
// the console is listed). Returns whether anything was erased.
bool sync_group_peers_prune(SyncGroupPeers *p, const SyncGroup *mine);

// `console` refused the link this console asked for (a SyncGroupEvent_Refused,
// once the list is saved): the view says so as long as the two are nothing to
// each other. Kept in the table only, so a restart forgets it. It ends when
// this console lists it again (the prune) or it asks for a link (its card).
void sync_group_peers_refused(SyncGroupPeers *p, const char *console);

// What another console is to this one.
typedef enum {
    SyncPeer_Seen,      // on the broker, nothing between the two
    SyncPeer_Request,   // it asks for a link, this console has not answered
    SyncPeer_Waiting,   // this console asked, it has not answered
    SyncPeer_Linked,
    SyncPeer_Left,      // this console unlinked or refused; it has not seen it yet
} SyncPeerStatus;

const char *sync_peer_status_name(SyncPeerStatus s);
SyncPeerStatus sync_group_status(const SyncGroup *mine, const char *self, const SyncGroupPeers *p, const char *console);

// What the cards change in this console's group, for the log.
typedef enum {
    SyncGroupEvent_Linked,     // a member asked for is now linked
    SyncGroupEvent_Refused,    // the console asked refused
    SyncGroupEvent_Unlinked,   // a linked member left
    SyncGroupEvent_Forgotten,  // a `left` entry the other one has seen: dropped
    SyncGroupEvent_Settings,   // the group's settings taken from a member's newer revision
    SyncGroupEvent_Dissolved,  // no member left: the group is over
} SyncGroupEventKind;

const char *sync_group_event_name(SyncGroupEventKind k);

typedef struct {
    SyncGroupEventKind kind;
    char               console[SYNC_ID_LEN + 1];   // "" for Dissolved
} SyncGroupEvent;

#define SYNC_GROUP_EVENTS_MAX (2 * SYNC_GROUP_MEMBERS_MAX + 2)

// Brings `mine` in line with the cards read so far: a member asked for that
// lists this console becomes linked, one that left or refused is dropped, a
// `left` entry the other has seen goes, and the settings of a linked member's
// higher revision are taken. With no member left the group is cleared. Returns
// how many events `ev` got (0: nothing changed); `mine` is to be saved when
// there are any.
size_t sync_group_settle(SyncGroup *mine, const char *self, const SyncGroupPeers *p, SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX]);

// The linked members, whose state and availability the engine follows.
size_t sync_group_followed(const SyncGroup *g, char ids[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1]);

// group_view.json: the group and every console known (the table's, and the
// members never seen). 0 when it does not fit.
// It also carries the play-time settings this console tells (`time`, as in the
// card) and the revision each other console tells (`time_rev`). A console that
// refused this one's request has `"refused":true` while it is only `seen`.
size_t sync_group_view_build(const SyncGroup *mine, const char *self, const SyncGroupPeers *p, const SyncTime *time, char *out,
                             size_t cap);

#ifdef __cplusplus
}
#endif
