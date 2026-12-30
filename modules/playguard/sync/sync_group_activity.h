// sync_group_activity — the play time the linked consoles give each other,
// so that one PlayGuard shows what the whole group played.
//
// Nothing new is published for the recent days: a linked console reads what
// the other one already keeps on the broker (its finished days
// `activity/<date>`, today's `activity`, its `names`). What the broker no
// longer holds is asked for: the console that wants it keeps a request,
// retained, and the other one answers from PlayGuard's dated history on its
// SD card, one day a message.
//
//   <base>/playguard/<other>/want   retained, by the console that asks:
//       {"schema":1,"seq":3,"from":"2026-01-01","after":"2026-03-04","until":null}
//     from:  the first day wanted (null: everything the other console kept);
//     after: the last day already put away, the answer starts after it (null: none);
//     until: the last day wanted (null: up to its last one);
//     seq:   a new number for each new request; the same number again (the
//            broker hands a retained request back at each connection) is not
//            answered twice. Cleared (empty) once answered.
//   <base>/playguard/<other>/days   not retained, by the console that answers:
//       {"schema":1,"seq":3,"date":"2026-03-05","page":0,"n":12,"of":300,
//        "rows":[{"title_id":"0100aaaabbbbcccc","name":"Star Meadow","account":"Ana",
//                 "uid":"<32 hex>","seconds":3600}],"last":true}
//       {"schema":1,"seq":3,"done":true,"n":300,"of":300,"first":"2026-01-02","through":"2026-12-28"}
//       {"schema":1,"seq":3,"done":true,"refused":true}      (it does not publish its play time)
//     One day a message, never two; a day that does not fit SYNC_GA_MSG_MAX is
//     cut in pages (`page` 0, 1…, `last` on the last one). `n` of `of` days is
//     the progress. A row is one of PlayGuard's `activity-daily` rows (no
//     `account`: every account together), with the account's id when the
//     console still has an account of that nickname. Rows PlayGuard imported
//     from a file are not the console's own and are not sent.
//
// What is received is put away apart from the console's own readings, one
// folder a linked console, `nand/<system>/sync/peers/<console>/`:
//   <YYYY>.json   `activity-daily`, schema 1, `source` "console:<id>", one row a
//                 line. A day read from the broker gives one row a game (no
//                 account, "via":"broker"), and rows without a game that an
//                 `activity-daily` reader skips: {"total":"account","uid":…}
//                 for each account's time and {"total":"homebrew"} for the
//                 homebrews'. A day answered from the other console's history
//                 replaces it; a day of the broker never replaces one of the
//                 history.
//   names.json, today.json   the other console's `names` and `activity`
//                 documents as they came.
//   index.json    schema 1, the agent's: the days held (`covered`, ranges of
//                 dates: a day outside them is not known, never "nothing
//                 played"), the place taken, and the request in progress with
//                 its progress. PlayGuard reads it.
//   pending.jsonl, day.part   what came and is not put away yet.
// Every file follows the `schema` rule: absent is empty, a newer one is left
// alone and never written over, unknown keys of a year file are kept.
//
// How far back to go is PlayGuard's choice, behind the PIN, in
// `nand/<system>/group_history.json` (the agent only reads it):
//   {"schema":1,"consoles":[{"id":"1a2b3c4d","mode":"from","from":"2026-09-30"}]}
//   mode "from": keep from that day on, ask the other console for what is
//   missing, erase what is older; "all": everything it kept; "none": nothing
//   is kept, what was is erased. No entry: the days of the broker, as they
//   come, and the days missed while this console was away.
//
// No allocation. The files are read and written with stdio, a line at a time.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_jread.h"
#include "sync_conf.h"
#include "sync_group.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_GA_SCHEMA      1
// The most a `days` message holds: below the 4096 bytes every version receives.
#define SYNC_GA_MSG_MAX     3800
#define SYNC_GA_LINE        1024    // a row, as a line of a file
#define SYNC_GA_TOKENS      768     // a day of the broker: about a hundred games
#define SYNC_GA_RANGES      16
#define SYNC_GA_SEEN        16      // the broker keeps 14 finished days
#define SYNC_GA_FOLD_DAYS   32      // put away once that many days wait
#define SYNC_GA_FOLD_DATES  64
#define SYNC_GA_QUIET_MS    5000ULL     // or once nothing came for that long
#define SYNC_GA_STALL_MS    120000ULL   // an answer that stopped is asked for again
#define SYNC_GA_YEAR_MIN    2017
#define SYNC_GA_YEAR_MAX    2099
#define SYNC_GA_PATH        192
// What a console tells another one is below `<base>/playguard/<the other's id>/`:
// an id right after "playguard/" is what a journal's filter already hides.
#define SYNC_GA_WANT_TOPIC  "want"
#define SYNC_GA_DAYS_TOPIC  "days"

// ---- a row ----

typedef struct {
    char     date[11];
    char     title_id[17];   // lower case, "" none
    char     name[257];
    char     account[65];
    char     uid[33];        // lower case, "" none
    char     total[12];      // "": a game's row; "account", "homebrew": a total without a game
    uint32_t seconds;
    bool     broker;         // read from a day of the broker ("via":"broker")
    bool     imported;       // PlayGuard took it from a file: not the console's own
} SyncGaRow;

// One line of a year file (leading spaces and a trailing comma allowed).
// false: not a row (the file's head and tail), or not a usable one.
bool sync_ga_row_parse(const char *line, size_t len, SyncGaRow *r);
// The row as JSON; `with_date` false for a row of a `days` message. 0: no room.
size_t sync_ga_row_write(const SyncGaRow *r, bool with_date, char *out, size_t cap);

// ---- PlayGuard's choice ----

typedef enum {
    SyncGaMode_Retained,   // no entry: the days of the broker and the ones missed
    SyncGaMode_None,
    SyncGaMode_From,
    SyncGaMode_All,
} SyncGaMode;

const char *sync_ga_mode_name(SyncGaMode m);

typedef struct {
    char       id[SYNC_ID_LEN + 1];
    SyncGaMode mode;
    char       from[11];
} SyncGaChoice;

typedef struct {
    bool         valid, newer;
    SyncGaChoice c[SYNC_GROUP_MEMBERS_MAX];
    size_t       n;
} SyncGaChoices;

// group_history.json. Unreadable or newer: no choice at all (the days of the
// broker); an entry this version cannot read is skipped alone.
void sync_ga_choices_parse(SyncGaChoices *c, const char *text, size_t len);
// The choice for `console`, and its first day in `from` ("" unless "from").
SyncGaMode sync_ga_choice(const SyncGaChoices *c, const char *console, char from[11]);

// ---- the request ----

typedef struct {
    uint32_t seq;
    char     from[11], after[11], until[11];   // "": null
} SyncGaWant;

size_t sync_ga_want_build(const SyncGaWant *w, char *out, size_t cap);
// false: not readable, or of a newer schema.
bool sync_ga_want_parse(SyncGaWant *w, const char *text, size_t len);

// ---- what a console holds of another one ----

typedef struct {
    char from[11], to[11];
} SyncGaRange;

typedef enum {
    SyncGaAsk_Idle,
    SyncGaAsk_Asking,      // the request is on the broker, nothing came yet
    SyncGaAsk_Receiving,
    SyncGaAsk_Done,
    SyncGaAsk_Refused,     // the other console does not publish its play time
} SyncGaAskState;

const char *sync_ga_ask_name(SyncGaAskState s);

typedef struct {
    bool           valid, newer;
    SyncGaRange    covered[SYNC_GA_RANGES];   // in order, apart by more than a day
    size_t         n_covered;
    uint32_t       bytes;                     // the year files together
    bool           floor_done;                // the history was asked for and answered…
    char           floor[11];                 // …from that day ("" with floor_done: everything)
    char           kept_from[11];             // nothing older is kept ("" no such limit)
    // The request in progress, or the last one.
    uint32_t       seq;
    SyncGaAskState state;
    bool           gap;                       // for days missed, not for the history chosen
    char           from[11], until[11];
    char           first[11], through[11];    // the first and the last day put away of it
    uint32_t       got, of;
    struct {
        char     date[11];
        uint32_t hash;
    } seen[SYNC_GA_SEEN];                     // the days of the broker put away, not to do it twice
} SyncGaIndex;

void   sync_ga_index_parse(SyncGaIndex *x, const char *text, size_t len);
size_t sync_ga_index_build(const SyncGaIndex *x, const char *console, char *out, size_t cap);
// The days the ranges hold.
uint32_t sync_ga_index_days(const SyncGaIndex *x);
bool     sync_ga_index_covers(const SyncGaIndex *x, const char *date);

// The caller's working memory (one for all the consoles: nothing here runs twice at once).
typedef struct {
    BlJTok toks[SYNC_GA_TOKENS];
    char   line[SYNC_GA_LINE];
    char   out[SYNC_GA_LINE + 96];
    struct {
        char     date[11];
        uint16_t block;      // the last whole block of that day in pending.jsonl
        bool     broker;
        bool     keep_old;   // a day of the broker over one of the history: the old rows stay
        bool     dropped;    // its year file is not ours to write
    } dates[SYNC_GA_FOLD_DATES];
    size_t n_dates;
} SyncGaWork;

typedef struct {
    char        dir[SYNC_GA_PATH];        // "": closed
    char        console[SYNC_ID_LEN + 1];
    SyncGaIndex index;
    uint32_t    pending_days;             // blocks waiting in pending.jsonl
    uint64_t    pending_at_ms;            // when the last one came
    uint64_t    retry_ms;                 // a file could not be written: not before then
    bool        fold_now;                 // the answer is over: put away at once
    uint64_t    heard_ms;                 // the last message of the answer, or when it was asked
    char        open_date[11];            // a day coming in pages
    int         open_page;
    uint32_t    open_rows;
    uint32_t    names_hash, today_hash;
    uint64_t    today_at_ms;
    uint32_t    want_hash;                // the request last published (0: none, or cleared)
    bool        want_dirty;
} SyncGaStore;

// Opens (and makes) `<root>/<console>/`, reads its index and what was left
// waiting. A newer index: the store is closed to writing (nothing is taken).
void sync_ga_store_open(SyncGaStore *s, const char *root, const char *console, uint64_t now_ms);
bool sync_ga_store_usable(const SyncGaStore *s);
// Removes everything kept of `console` under `root`, and the folder.
bool sync_ga_store_erase(const char *root, const char *console);

// A finished day of the broker (`activity/<date>`), as it came. false: not
// taken (not final, unreadable, newer, the same as last time, too large).
bool sync_ga_store_day(SyncGaStore *s, SyncGaWork *w, const char *text, size_t len, uint64_t now_ms);

typedef enum {
    SyncGaDays_Ignored,   // unreadable, newer, or not the answer to the request in progress
    SyncGaDays_Page,      // a page of a day that goes on
    SyncGaDays_Day,
    SyncGaDays_Done,
    SyncGaDays_Refused,
} SyncGaDays;

// A message of the answer (`<this console>/days`).
SyncGaDays sync_ga_store_days(SyncGaStore *s, SyncGaWork *w, const char *text, size_t len, uint64_t now_ms);

// `names` or `activity` as it came, written when it changed (`every_ms`: not
// more often; 0: at once). len 0: removed. Returns whether the file changed.
bool sync_ga_store_names(SyncGaStore *s, const char *text, size_t len);
bool sync_ga_store_today(SyncGaStore *s, const char *text, size_t len, uint64_t now_ms, uint64_t every_ms);

// Whether what waits is to be put away now.
bool sync_ga_store_fold_due(const SyncGaStore *s, uint64_t now_ms);
// Puts away what waits into the year files, nothing older than `floor` ("":
// no limit), and writes the index. A day of the broker that comes more than a
// day after the last one held starts a request for the days between. false: a
// file could not be written, it waits. Also true with nothing to do.
bool sync_ga_store_fold(SyncGaStore *s, SyncGaWork *w, const char *floor, uint64_t now_ms);
// Erases what is older than `floor`. Returns whether anything changed.
bool sync_ga_store_trim(SyncGaStore *s, SyncGaWork *w, const char *floor);
bool sync_ga_store_save(SyncGaStore *s);

// What to ask the other console, by PlayGuard's choice and what is held:
// brings the request of the index up to date (a new one, one asked again
// after `resumed` — the link or the other console is back — or after
// SYNC_GA_STALL_MS without a message while `peer_online`). Returns whether the
// request changed: it is then to be published (sync_ga_store_want).
bool sync_ga_store_plan(SyncGaStore *s, SyncGaMode mode, const char *from, bool resumed, bool peer_online, uint64_t now_ms);
// The request as it is to stand on the broker: its document, or 0 when none
// is wanted (the topic is cleared).
size_t sync_ga_store_want(const SyncGaStore *s, char *out, size_t cap);

// ---- answering ----

typedef struct {
    char        uid[33];
    const char *nickname;
} SyncGaAccount;

typedef struct {
    char     console[SYNC_ID_LEN + 1];   // "": free
    bool     active;                      // days are still to be sent
    uint32_t seq;
    char     from[11], until[11], after[11];   // after: the last day wholly sent
    uint8_t  years[(SYNC_GA_YEAR_MAX - SYNC_GA_YEAR_MIN) / 8 + 1];   // the year files there are
    int      year;
    long     pos, size;                   // where the next row is in that year's file, and the file's size then
    char     open[11];                    // a day being sent in pages
    int      page;
    uint32_t open_rows;                   // its rows sent so far
    uint32_t n, of;
    char     first[11];
    uint8_t  retries;
    uint32_t skipped;                     // lines that were no usable row
} SyncGaSend;

// Starts answering `want` for `console` from PlayGuard's history in
// `archive_dir` (`nand/<system>/activity`): finds the years and counts the days.
void sync_ga_send_start(SyncGaSend *s, SyncGaWork *w, const char *archive_dir, const char *console, const SyncGaWant *want);
// The next message (a day, a page, then the last one: "done"), 0 when there
// is nothing to send now (not active, or a file being replaced: later).
// `*s` is only moved once the message is built: a caller that could not send
// it keeps a copy of `*s` from before and puts it back.
size_t sync_ga_send_next(SyncGaSend *s, SyncGaWork *w, const char *archive_dir, const SyncGaAccount *accounts, size_t n_accounts,
                         char *out, size_t cap);
// The answer of a console that does not publish its play time.
size_t sync_ga_send_refuse(uint32_t seq, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
