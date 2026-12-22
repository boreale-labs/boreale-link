// sync_owners — nand/<system>/homebrew_owners.json, PlayGuard's file of which
// account plays each homebrew ("Who plays the homebrews"), as the agent reads
// it to add their time to that account's (playlog_owner_days):
//   {"schema": 1, "titles": {"<16 hex>": {"account": "<32 hex, upper case>"}}}
// Read only: PlayGuard alone writes it. Unknown keys are skipped; a newer
// schema is read as no file at all. No allocation: the tokens are the caller's.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stddef.h>

#include "bl_jread.h"
#include "../util/playlog.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_OWNERS_SCHEMA 1

typedef enum {
    SyncOwners_Read,         // `o` holds what it says (maybe nobody)
    SyncOwners_Newer,        // a newer schema
    SyncOwners_Unreadable,   // not JSON, not whole, or not this document
    SyncOwners_TooLong,      // more than `n_toks` tokens
} SyncOwnersStatus;

// `o` is empty unless SyncOwners_Read. An entry that is no title ID with an
// account, or for which there is no room, is left out and counted (`skipped`).
SyncOwnersStatus sync_owners_parse(PlayLogOwners *o, const char *text, size_t len, BlJTok *toks, int n_toks);

#ifdef __cplusplus
}
#endif
