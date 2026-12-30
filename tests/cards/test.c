// sync_cards: which cards a snapshot gives, and the words of agent-cards.txt.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <string.h>

#include "check.h"
#include "sync_cards.h"

static void test_notices(void)
{
    SyncCards c = { 0 };
    SyncCard out[SYNC_CARDS_MAX];
    const SyncNotice warn = { "time_warning", 1, 0, 10, NULL };
    const SyncNotice limit = { "play_blocked", 1, 0, -1, "limit" };
    const SyncNotice bed = { "play_blocked", 1, 0, -1, "bedtime" };
    const SyncNotice other = { "play_started", 1, 0, -1, NULL };
    CHECK(sync_cards_step(&c, &warn, 1, "2026-12-30", 0, true, out) == 1);
    CHECK(out[0].kind == SyncCard_Warning && out[0].minutes == 10);
    CHECK(sync_cards_step(&c, &other, 1, "2026-12-30", 0, false, out) == 0);
    // The console's alarm already says that play is over.
    CHECK(sync_cards_step(&c, &limit, 1, "2026-12-30", 0, true, out) == 0);
    CHECK(sync_cards_step(&c, &limit, 1, "2026-12-30", 0, false, out) == 1 && out[0].kind == SyncCard_Limit);
    CHECK(sync_cards_step(&c, &bed, 1, "2026-12-30", 0, false, out) == 1 && out[0].kind == SyncCard_Bedtime);
}

static void test_extra_time(void)
{
    SyncCards c = { 0 };
    SyncCard out[SYNC_CARDS_MAX];
    // What was already given before the first snapshot is not told.
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", 15, true, out) == 0);
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", 45, true, out) == 1);
    CHECK(out[0].kind == SyncCard_Added && out[0].minutes == 30);
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", 45, true, out) == 0);
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", -1, true, out) == 0);   // not known: nothing forgotten
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", 0, true, out) == 0);    // taken back
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-30", 5, true, out) == 1 && out[0].minutes == 5);
    CHECK(sync_cards_step(&c, NULL, 0, "2026-12-31", 20, true, out) == 0);   // a new day
}

static void test_words(void)
{
    SyncCardTexts t;
    char title[SYNC_CARDS_TITLE_MAX], text[SYNC_CARDS_TEXT_MAX];
    const SyncCard warn = { SyncCard_Warning, 7 }, bed = { SyncCard_Bedtime, -1 };
    sync_cards_texts(&t, "", 0);   // no file
    sync_cards_words(&t, &warn, title, text);
    CHECK(!strcmp(title, "Play time") && !strcmp(text, "7 min left today"));
    const char *fr = "schema=1\nwarning_title=Temps de jeu\nwarning=Encore {} min\nbedtime=C'est l'heure\nfuture=x\nlimit=\n";
    sync_cards_texts(&t, fr, strlen(fr));
    sync_cards_words(&t, &warn, title, text);
    CHECK(!strcmp(title, "Temps de jeu") && !strcmp(text, "Encore 7 min"));
    sync_cards_words(&t, &bed, title, text);
    CHECK(!strcmp(title, "Play time") && !strcmp(text, "C'est l'heure"));
    CHECK(!strcmp(t.text[SyncCard_Limit], "Today's play time is over"));   // an empty value keeps English
    const char *newer = "schema=2\nwarning=other {}\n";
    sync_cards_texts(&t, newer, strlen(newer));
    sync_cards_words(&t, &warn, title, text);
    CHECK(!strcmp(text, "7 min left today"));
}

int main(void)
{
    test_notices();
    test_extra_time();
    test_words();
    return CHECK_DONE("cards: assertions passed");
}
