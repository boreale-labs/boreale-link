// sync_people — who plays on the linked consoles: the account of one console
// and the account of another that are the same person. An account id means
// nothing on another console, so the parent says it in PlayGuard, and the
// table is the same on every console of the group (sync_group.h).
//
// PlayGuard writes `nand/<system>/people.json` (behind the parental PIN) and
// the agent publishes it, retained, on `<base>/playguard/people`. A linked
// console takes the table of another one when it is newer: a higher revision,
// or the same one written by the lower console id (two parents, two consoles,
// at the same time: everyone ends with the same table). A table of another
// group is never taken, and goes when this console leaves its group.
//
// schema 1; unknown keys are skipped and kept when the file is rewritten, a
// newer schema is "no table" and is never written over:
//     {"schema":1,"group":"7f3a9c21","rev":3,"by":"1a2b3c4d",
//      "people":[{"id":"5be1c0de","name":"Ana","accounts":[
//          {"console":"1a2b3c4d","uid":"<32 hex>"},
//          {"console":"9c8d7e6f","uid":"<32 hex>"}]}]}
//   group:  the id of the group it belongs to.
//   rev, by: the revision, and the console that wrote it.
//   people: each with its id (1..16 of [0-9a-z_-]), the name the parent sees
//           and its accounts. An account is in one person at most; a person
//           with a single account is one the parent said to keep apart.
//
// No allocation, no console call, no clock.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_jread.h"
#include "sync_group.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_PEOPLE_SCHEMA       1
#define SYNC_PEOPLE_MAX          32   // persons
#define SYNC_PEOPLE_ACCOUNTS_MAX 64   // eight consoles of eight accounts
#define SYNC_PEOPLE_NAME_MAX     65
#define SYNC_PEOPLE_UID_LEN      32
// The most the file is rewritten to: below what a console receives in one packet.
#define SYNC_PEOPLE_FILE_MAX     7168
#define SYNC_PEOPLE_TOKENS       768
// The document's topic below `<base>/playguard/`.
#define SYNC_PEOPLE_TOPIC        "people"

typedef struct {
    char id[SYNC_GROUP_ID_MAX];
    char name[SYNC_PEOPLE_NAME_MAX];
} SyncPerson;

typedef struct {
    char    console[SYNC_ID_LEN + 1];
    char    uid[SYNC_PEOPLE_UID_LEN + 1];   // lower case
    uint8_t person;                         // index in `people`
} SyncPersonAccount;

typedef struct {
    bool              valid;   // a readable document of a schema this version knows
    bool              newer;   // a newer schema: nothing was read, the file is not ours to write
    char              group[SYNC_GROUP_ID_MAX];
    uint32_t          rev;
    char              by[SYNC_ID_LEN + 1];
    SyncPerson        people[SYNC_PEOPLE_MAX];
    size_t            n_people;
    SyncPersonAccount accounts[SYNC_PEOPLE_ACCOUNTS_MAX];
    size_t            n_accounts;
} SyncPeople;

void sync_people_clear(SyncPeople *p);
// people.json or another console's document. `toks`: the caller's array of
// SYNC_PEOPLE_TOKENS. Anything unusable leaves `valid` false and the table
// empty; an entry this version cannot read is skipped alone.
void sync_people_parse(SyncPeople *p, const char *text, size_t len, BlJTok *toks, int n_toks);

bool sync_people_uid_ok(const char *uid);   // 32 lower-case hex digits

// The person `console`'s account `uid` is, an index in `people`; -1: none.
int sync_people_of(const SyncPeople *p, const char *console, const char *uid);
int sync_people_person(const SyncPeople *p, const char *id);   // by its id; -1: none

// ---- what PlayGuard does, behind the PIN (each returns whether `p` changed) ----

// Puts the account in the person `id`, made with `name` when there is none,
// and takes it out of the person it was in. A person left without an account
// is removed. false: a bad argument, already so, or no room.
bool sync_people_put(SyncPeople *p, const char *id, const char *name, const char *console, const char *uid);
// Takes the account out of the table: it stands on its own, undecided.
bool sync_people_remove(SyncPeople *p, const char *console, const char *uid);
// Takes every account of `console` out (it was unlinked).
bool sync_people_forget(SyncPeople *p, const char *console);
// Before saving a change: the next revision, of this group, written by `self`.
void sync_people_stamp(SyncPeople *p, const char *group, const char *self);

// ---- between consoles ----

// Whether `theirs`, a linked console's table, replaces `mine` on a console of
// the group `group`.
bool sync_people_takes(const SyncPeople *mine, const SyncPeople *theirs, const char *group);

// The document for `p`, from the file as it is (`text`, `len`; 0: none):
// every key this version does not know is kept as written. false (`out`
// empty) when the file is of a newer schema or `cap` is too small.
bool sync_people_rewrite(const char *text, size_t len, const SyncPeople *p, BlJTok *toks, int n_toks,
                         char *out, size_t cap, size_t *n);

#ifdef __cplusplus
}
#endif
