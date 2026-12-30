// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "sync_cards.h"

#include <stdio.h>
#include <string.h>

#include "bl_kv.h"

size_t sync_cards_step(SyncCards *c, const SyncNotice *n, size_t count, const char *date, int extra_min, bool alarm_on,
                       SyncCard out[SYNC_CARDS_MAX])
{
    size_t k = 0;
    for (size_t i = 0; i < count && i < SYNC_NOTICE_MAX; i++) {
        if (!strcmp(n[i].event_type, "time_warning") && n[i].minutes_left > 0) {
            out[k++] = (SyncCard){ SyncCard_Warning, n[i].minutes_left };
        } else if (!strcmp(n[i].event_type, "play_blocked") && !alarm_on && n[i].blocked_by) {
            out[k++] = (SyncCard){ strcmp(n[i].blocked_by, "bedtime") ? SyncCard_Limit : SyncCard_Bedtime, -1 };
        }
    }
    if (!date || !date[0] || extra_min < 0) return k;
    if (c->seen && !strcmp(c->date, date) && extra_min > c->extra_min)
        out[k++] = (SyncCard){ SyncCard_Added, extra_min - c->extra_min };
    c->seen = true;
    snprintf(c->date, sizeof(c->date), "%s", date);
    c->extra_min = extra_min;
    return k;
}

static const char *const TITLE_KEYS[SyncCard_Count] = { "warning_title", "added_title", "blocked_title", "blocked_title" };
static const char *const TEXT_KEYS[SyncCard_Count] = { "warning", "added", "limit", "bedtime" };

static void defaults(SyncCardTexts *t)
{
    static const char *const text[SyncCard_Count] = { "{} min left today", "{} more min today", "Today's play time is over",
                                                      "It is bedtime" };
    for (int i = 0; i < SyncCard_Count; i++) {
        snprintf(t->title[i], sizeof(t->title[i]), "Play time");
        snprintf(t->text[i], sizeof(t->text[i]), "%s", text[i]);
    }
}

static void on_kv(void *ctx, const char *key, const char *value)
{
    SyncCardTexts *t = (SyncCardTexts *)ctx;
    if (!value[0]) return;
    for (int i = 0; i < SyncCard_Count; i++) {
        if (!strcmp(key, TITLE_KEYS[i])) snprintf(t->title[i], sizeof(t->title[i]), "%s", value);
        if (!strcmp(key, TEXT_KEYS[i])) snprintf(t->text[i], sizeof(t->text[i]), "%s", value);
    }
}

void sync_cards_texts(SyncCardTexts *t, const char *file, size_t len)
{
    defaults(t);
    if (!len) return;
    BlKvFile f;
    char kept[8];   // never written back
    bl_kv_file_init(&f, kept, sizeof(kept));
    bl_kv_read(&f, file, len, on_kv, t);
    if (f.schema > SYNC_CARDS_SCHEMA) defaults(t);
}

void sync_cards_words(const SyncCardTexts *t, const SyncCard *card, char title[SYNC_CARDS_TITLE_MAX],
                      char text[SYNC_CARDS_TEXT_MAX])
{
    snprintf(title, SYNC_CARDS_TITLE_MAX, "%s", t->title[card->kind]);
    const char *from = t->text[card->kind];
    const char *mark = card->minutes >= 0 ? strstr(from, "{}") : NULL;
    if (mark) snprintf(text, SYNC_CARDS_TEXT_MAX, "%.*s%d%s", (int)(mark - from), from, card->minutes, mark + 2);
    else snprintf(text, SYNC_CARDS_TEXT_MAX, "%s", from);
}
