// sync_cards — what the agent tells the player on the screen (Switch 2 only,
// agent/source/agent_cards.c draws them): a few minutes left of today's limit,
// extra time given, and games blocked while the console's own alarm is off.
// The warning and the block are sync_watch's events; extra time is today's
// total growing between two snapshots. The words are PlayGuard's, in the
// console's language, from sd:/config/boreale/agent-cards.txt (`schema` 1,
// read only here); a missing file, key or newer schema reads in English.
//
//     schema=1
//     warning_title=Play time
//     warning={} min left today          {} is the number of minutes
//     added_title=Play time
//     added={} more min today
//     blocked_title=Play time
//     limit=Today's play time is over
//     bedtime=It is bedtime
//
// Pure: no allocation, no console API. Tested by tests/cards.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "sync_notice.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SYNC_CARDS_FILE      "config/boreale/agent-cards.txt"   // under the SD card's root
#define SYNC_CARDS_SCHEMA    1
#define SYNC_CARDS_TITLE_MAX 64
#define SYNC_CARDS_TEXT_MAX  192
#define SYNC_CARDS_MAX       (SYNC_NOTICE_MAX + 1)

typedef enum {
    SyncCard_Warning = 0,   // a few minutes left
    SyncCard_Added,         // extra time given today
    SyncCard_Limit,         // blocked: today's limit
    SyncCard_Bedtime,       // blocked: bedtime
    SyncCard_Count,
} SyncCardKind;

typedef struct {
    SyncCardKind kind;
    int          minutes;   // Warning: left; Added: given; else -1
} SyncCard;

// Zero-initialize it.
typedef struct {
    bool seen;
    char date[11];
    int  extra_min;
} SyncCards;

typedef struct {
    char title[SyncCard_Count][SYNC_CARDS_TITLE_MAX];
    char text[SyncCard_Count][SYNC_CARDS_TEXT_MAX];
} SyncCardTexts;

// The cards of one snapshot: its notices (sync_watch_step's), today's date and
// extra minutes (-1: not known), and whether the console's alarm will sound.
// The first snapshot and a new day tell no extra time.
size_t sync_cards_step(SyncCards *c, const SyncNotice *n, size_t count, const char *date, int extra_min, bool alarm_on,
                       SyncCard out[SYNC_CARDS_MAX]);

// The words of the file; `len` 0 when there is none.
void sync_cards_texts(SyncCardTexts *t, const char *file, size_t len);

// The title and the text of a card, `{}` replaced by its minutes.
void sync_cards_words(const SyncCardTexts *t, const SyncCard *card, char title[SYNC_CARDS_TITLE_MAX],
                      char text[SYNC_CARDS_TEXT_MAX]);

#ifdef __cplusplus
}
#endif
