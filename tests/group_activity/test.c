// sync_group_activity: the play time the linked consoles give each other. The
// documents and their schema rule (absent, newer, unknown key), a day of the
// broker put away, the history asked for and answered a day a message (pages,
// an answer cut and asked again, a file written again meanwhile), which of
// the two wins, the days missed, what is erased.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "sync_group_activity.h"

#define A "0a0a0a0a"   // the living room's console: it asks
#define B "0b0b0b0b"   // the bedroom's: it answers
#define UID_ANA "000000000000000000000000000000a1"

static SyncGaWork work;
static char       tmp[128], root[160], archive[160];

static void fresh(void)
{
    snprintf(tmp, sizeof(tmp), "/tmp/bl-gact-XXXXXX");
    REQUIRE(mkdtemp(tmp) != NULL);
    snprintf(root, sizeof(root), "%s/peers", tmp);
    snprintf(archive, sizeof(archive), "%s/activity", tmp);
    mkdir(archive, 0777);
}

// A file of the test, made with stated rights.
static FILE *wopen(const char *path, bool append)
{
    const int fd = open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
    return fd < 0 ? NULL : fdopen(fd, append ? "ab" : "wb");
}

static void put(const char *dir, const char *name, const char *text)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = wopen(path, false);
    REQUIRE(f != NULL);
    fputs(text, f);
    fclose(f);
}

static char file_text[65536];
static const char *get(const char *dir, const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    file_text[0] = '\0';
    if (!f) return NULL;
    const size_t n = fread(file_text, 1, sizeof(file_text) - 1, f);
    fclose(f);
    file_text[n] = '\0';
    return file_text;
}

static unsigned count(const char *text, const char *what)
{
    unsigned n = 0;
    for (const char *p = text; p && (p = strstr(p, what)); p += strlen(what)) n++;
    return n;
}

static const char *peer_dir(void)
{
    static char dir[200];
    snprintf(dir, sizeof(dir), "%s/" B, root);
    return dir;
}

// A finished day as the other console keeps it on the broker.
static const char *day_doc(const char *date, unsigned seconds)
{
    static char doc[512];
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"source\":\"agent\",\"ts\":1791000000,\"local_date\":\"%s\",\"final\":true,\"total_s\":%u,\"total_min\":%u,"
             "\"homebrew_s\":600,\"homebrew_min\":10,\"per_app\":[{\"app_id\":\"0100AAAABBBBCCCC\",\"s\":%u,\"min\":%u}],"
             "\"per_account\":[{\"uid\":\"" UID_ANA "\",\"s\":%u,\"min\":%u}]}",
             date, seconds + 600, (seconds + 600) / 60, seconds, seconds / 60, seconds, seconds / 60);
    return doc;
}

// ---- the documents ----

static void test_rows(void)
{
    SyncGaRow r;
    const char *line = "  {\"account\":\"Ana\",\"date\":\"2026-11-01\",\"name\":\"Star Meadow\",\"seconds\":3600,\"source\":\"console\",\"title_id\":\"0100AAAABBBBCCCC\"},\n";
    CHECK(sync_ga_row_parse(line, strlen(line), &r));
    CHECK(!strcmp(r.date, "2026-11-01") && !strcmp(r.title_id, "0100aaaabbbbcccc") && !strcmp(r.name, "Star Meadow"));
    CHECK(!strcmp(r.account, "Ana") && r.seconds == 3600 && !r.imported && !r.broker && !r.total[0]);
    char out[512];
    CHECK(sync_ga_row_write(&r, true, out, sizeof(out)));
    CHECK(!strcmp(out, "{\"date\":\"2026-11-01\",\"title_id\":\"0100aaaabbbbcccc\",\"name\":\"Star Meadow\",\"account\":\"Ana\",\"seconds\":3600}"));
    CHECK(sync_ga_row_write(&r, false, out, sizeof(out)) && !strstr(out, "date"));
    // Minutes of a file kept by hand, an import, a total without a game.
    line = "{\"date\":\"2026-11-02\",\"name\":\"Star Meadow\",\"minutes\":30,\"source\":\"import:old.csv:2026-11-03\"}";
    CHECK(sync_ga_row_parse(line, strlen(line), &r) && r.seconds == 1800 && r.imported);
    line = "{\"date\":\"2026-11-02\",\"uid\":\"" UID_ANA "\",\"seconds\":60,\"total\":\"account\",\"via\":\"broker\"}";
    CHECK(sync_ga_row_parse(line, strlen(line), &r) && !strcmp(r.total, "account") && r.broker && !strcmp(r.uid, UID_ANA));
    // Not rows: the file's head and tail, a day that is none, no game, too long a time.
    static const char *const BAD[] = { "{", " \"rows\": [", " ]", "}", "{\"date\":\"2026-02-30\",\"name\":\"x\",\"seconds\":1}",
                                       "{\"date\":\"2026-11-02\",\"seconds\":1}", "{\"date\":\"2026-11-02\",\"name\":\"x\",\"seconds\":86401}",
                                       "{\"date\":\"2026-11-02\",\"title_id\":\"xyz\",\"seconds\":1}", "{\"date\":\"2026-11-02\",\"name\":\"x\"}" };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) CHECK(!sync_ga_row_parse(BAD[i], strlen(BAD[i]), &r));
}

static SyncGaChoices choices(const char *text)
{
    SyncGaChoices c;
    sync_ga_choices_parse(&c, text, strlen(text));
    return c;
}

static void test_choices(void)
{
    char from[11];
    SyncGaChoices c = choices("{\"schema\":1,\"later\":true,\"consoles\":[{\"id\":\"" B "\",\"mode\":\"from\",\"from\":\"2026-09-30\",\"more\":1},"
                              "{\"id\":\"0c0c0c0c\",\"mode\":\"all\"},{\"id\":\"0d0d0d0d\",\"mode\":\"none\"},"
                              "{\"id\":\"0e0e0e0e\",\"mode\":\"someday\"},{\"id\":\"0f0f0f0f\",\"mode\":\"from\"},{\"id\":\"nope\",\"mode\":\"all\"}]}");
    CHECK(c.valid && !c.newer && c.n == 3);   // an unknown key is passed over; an entry not read is skipped alone
    CHECK(sync_ga_choice(&c, B, from) == SyncGaMode_From && !strcmp(from, "2026-09-30"));
    CHECK(sync_ga_choice(&c, "0c0c0c0c", from) == SyncGaMode_All && !from[0]);
    CHECK(sync_ga_choice(&c, "0d0d0d0d", from) == SyncGaMode_None);
    CHECK(sync_ga_choice(&c, "0e0e0e0e", from) == SyncGaMode_Retained);   // a later version's mode: as with no entry
    CHECK(sync_ga_choice(&c, "0f0f0f0f", from) == SyncGaMode_Retained);   // "from" without a day
    // Absent, not JSON, newer: no choice at all, and never an error.
    c = choices("");
    CHECK(!c.valid && !c.newer && sync_ga_choice(&c, B, from) == SyncGaMode_Retained);
    c = choices("not json");
    CHECK(!c.valid && !c.newer);
    c = choices("{\"schema\":2,\"consoles\":[{\"id\":\"" B "\",\"mode\":\"all\"}]}");
    CHECK(!c.valid && c.newer && sync_ga_choice(&c, B, from) == SyncGaMode_Retained);
    CHECK(!strcmp(sync_ga_mode_name(SyncGaMode_All), "all") && !strcmp(sync_ga_mode_name(SyncGaMode_Retained), "retained"));
}

static void test_want(void)
{
    SyncGaWant w = { .seq = 3, .from = "2026-01-01", .after = "2026-03-04" }, back;
    char doc[160];
    const size_t n = sync_ga_want_build(&w, doc, sizeof(doc));
    CHECK(n && !strcmp(doc, "{\"schema\":1,\"seq\":3,\"from\":\"2026-01-01\",\"after\":\"2026-03-04\",\"until\":null}"));
    CHECK(sync_ga_want_parse(&back, doc, n) && back.seq == 3 && !strcmp(back.from, "2026-01-01") && !strcmp(back.after, "2026-03-04") && !back.until[0]);
    const char *all = "{\"seq\":1,\"later\":[1,2]}";   // no schema counts as 1; an unknown key is passed over
    CHECK(sync_ga_want_parse(&back, all, strlen(all)) && back.seq == 1 && !back.from[0] && !back.after[0]);
    static const char *const BAD[] = { "", "x", "{\"schema\":2,\"seq\":1}", "{\"schema\":1}", "{\"schema\":1,\"seq\":0}",
                                       "{\"schema\":1,\"seq\":1,\"from\":\"yesterday\"}" };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) CHECK(!sync_ga_want_parse(&back, BAD[i], strlen(BAD[i])));
}

static void test_index(void)
{
    SyncGaIndex x;
    sync_ga_index_parse(&x, "", 0);
    CHECK(!x.valid && !x.newer && x.n_covered == 0);
    const char *newer = "{\"schema\":2,\"covered\":[[\"2026-01-01\",\"2026-01-02\"]]}";
    sync_ga_index_parse(&x, newer, strlen(newer));
    CHECK(!x.valid && x.newer && x.n_covered == 0);
    const char *doc = "{\"schema\":1,\"console\":\"" B "\",\"later\":{\"a\":1},\"covered\":[[\"2026-03-10\",\"2026-03-12\"],[\"2026-01-01\",\"2026-01-31\"],"
                      "[\"2026-02-01\",\"2026-02-03\"],[\"bad\",\"2026-01-01\"]],\"bytes\":1234,\"kept_from\":\"2026-01-01\","
                      "\"floor\":{\"done\":true,\"from\":null},\"request\":{\"seq\":7,\"state\":\"receiving\",\"goal\":\"gap\",\"from\":\"2026-02-04\","
                      "\"until\":\"2026-03-09\",\"first\":null,\"through\":\"2026-02-20\",\"got\":17,\"of\":34},\"seen\":[[\"2026-03-12\",99]]}";
    sync_ga_index_parse(&x, doc, strlen(doc));
    CHECK(x.valid && x.n_covered == 2);   // in order, and the two periods that touch are one
    CHECK(!strcmp(x.covered[0].from, "2026-01-01") && !strcmp(x.covered[0].to, "2026-02-03") && !strcmp(x.covered[1].from, "2026-03-10"));
    CHECK(sync_ga_index_days(&x) == 34 + 3 && sync_ga_index_covers(&x, "2026-02-03") && !sync_ga_index_covers(&x, "2026-02-04"));
    CHECK(x.bytes == 1234 && x.floor_done && !x.floor[0] && !strcmp(x.kept_from, "2026-01-01"));
    // A request that was on its way is asked again.
    CHECK(x.seq == 7 && x.state == SyncGaAsk_Asking && x.gap && !strcmp(x.through, "2026-02-20") && x.got == 17 && x.of == 34);
    CHECK(!strcmp(x.seen[0].date, "2026-03-12") && x.seen[0].hash == 99);
    char out[3072];
    const size_t n = sync_ga_index_build(&x, B, out, sizeof(out));
    SyncGaIndex y;
    sync_ga_index_parse(&y, out, n);
    CHECK(n && y.valid && y.n_covered == 2 && y.seq == 7 && y.gap && y.floor_done && !strcmp(y.until, "2026-03-09"));
    CHECK(strstr(out, "\"days\":37") && strstr(out, "\"goal\":\"gap\""));
}

// ---- the days of the broker ----

static void test_broker_days(void)
{
    fresh();
    SyncGaStore s;
    sync_ga_store_open(&s, root, B, 1000);
    CHECK(sync_ga_store_usable(&s) && s.index.valid);
    const char *d = day_doc("2026-12-27", 3600);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 1000));
    d = day_doc("2026-12-28", 1800);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 1100));
    CHECK(!sync_ga_store_day(&s, &work, d, strlen(d), 1200));   // the broker hands it back at each connection: once is enough
    // Not finished days: today's document, a newer schema, no date, not JSON.
    static const char *const NOT[] = { "{\"schema\":1,\"local_date\":\"2026-12-29\",\"final\":false,\"per_app\":[]}",
                                       "{\"schema\":2,\"local_date\":\"2026-12-26\",\"final\":true,\"per_app\":[]}", "{\"schema\":1,\"final\":true}", "online" };
    for (size_t i = 0; i < sizeof(NOT) / sizeof(NOT[0]); i++) CHECK(!sync_ga_store_day(&s, &work, NOT[i], strlen(NOT[i]), 1300));
    CHECK(s.pending_days == 2 && !sync_ga_store_fold_due(&s, 1300));
    CHECK(sync_ga_store_fold_due(&s, 1100 + SYNC_GA_QUIET_MS));
    CHECK(sync_ga_store_fold(&s, &work, "", 7000));
    CHECK(s.pending_days == 0 && !get(peer_dir(), "pending.jsonl"));
    const char *y = get(peer_dir(), "2026.json");
    if (!CHECK(y != NULL)) return;
    CHECK(strstr(y, "\"schema\": 1") && strstr(y, "\"source\": \"console:" B "\""));
    // One row a game, one an account's time, one the homebrews': three a day.
    CHECK(count(y, "\"date\":\"2026-12-27\"") == 3 && count(y, "\"date\":\"2026-12-28\"") == 3);
    CHECK(strstr(y, "{\"date\":\"2026-12-27\",\"title_id\":\"0100aaaabbbbcccc\",\"seconds\":3600,\"via\":\"broker\"}"));
    CHECK(strstr(y, "{\"date\":\"2026-12-27\",\"uid\":\"" UID_ANA "\",\"seconds\":3600,\"total\":\"account\",\"via\":\"broker\"}"));
    CHECK(strstr(y, "{\"date\":\"2026-12-28\",\"seconds\":600,\"total\":\"homebrew\",\"via\":\"broker\"}"));
    CHECK(s.index.n_covered == 1 && !strcmp(s.index.covered[0].from, "2026-12-27") && !strcmp(s.index.covered[0].to, "2026-12-28"));
    CHECK(s.index.bytes == strlen(y) && s.index.state == SyncGaAsk_Idle);
    // The day changed on the other console: its rows are replaced, not added.
    d = day_doc("2026-12-28", 2400);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 8000) && sync_ga_store_fold(&s, &work, "", 20000));
    y = get(peer_dir(), "2026.json");
    CHECK(y && count(y, "\"date\":\"2026-12-28\"") == 3 && strstr(y, "\"seconds\":2400") && !strstr(y, "\"seconds\":1800"));
    CHECK(count(y, "\"date\":\"2026-12-27\"") == 3);
    // What is kept survives the agent: read back from the index.
    SyncGaStore again;
    sync_ga_store_open(&again, root, B, 30000);
    CHECK(again.index.n_covered == 1 && sync_ga_index_days(&again.index) == 2);
    CHECK(!sync_ga_store_day(&again, &work, d, strlen(d), 30000));
    // Its names and today's activity, as they came; cleared, they go.
    CHECK(sync_ga_store_names(&s, "{\"schema\":1}", 12) && !sync_ga_store_names(&s, "{\"schema\":1}", 12));
    CHECK(get(peer_dir(), "names.json") && !strcmp(file_text, "{\"schema\":1}"));
    CHECK(sync_ga_store_today(&s, "{\"a\":1}", 7, 40000, 300000) && !sync_ga_store_today(&s, "{\"a\":2}", 7, 41000, 300000));
    CHECK(sync_ga_store_today(&s, "{\"a\":2}", 7, 40000 + 300000, 300000));
    CHECK(sync_ga_store_names(&s, "", 0) && !get(peer_dir(), "names.json"));
    // Unlinking erases everything kept of that console.
    CHECK(sync_ga_store_erase(root, B) && !get(peer_dir(), "2026.json") && !get(peer_dir(), "index.json"));
    CHECK(!sync_ga_store_erase(root, B) && !sync_ga_store_erase(root, "../x"));
}

// ---- the history, asked for and answered ----

// PlayGuard's own history on the answering console, as PlayGuard writes it.
static void write_archive(void)
{
    put(archive, "2025.json",
        "{\n \"schema\": 1,\n \"source\": \"PlayGuard\",\n \"rows\": [\n"
        "  {\"date\":\"2025-12-30\",\"name\":\"Star Meadow\",\"seconds\":1200,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"account\":\"Ana\",\"date\":\"2025-12-30\",\"name\":\"Star Meadow\",\"seconds\":900,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"date\":\"2025-12-31\",\"name\":\"Pebble Kart\",\"seconds\":600,\"source\":\"console\",\"title_id\":\"0100ddddeeeeffff\"}\n ]\n}\n");
    put(archive, "2026.json",
        "{\n \"schema\": 1,\n \"source\": \"PlayGuard\",\n \"rows\": [\n"
        "  {\"date\":\"2026-01-02\",\"name\":\"Star Meadow\",\"seconds\":300,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"date\":\"2026-01-02\",\"name\":\"Old Save\",\"seconds\":7200,\"source\":\"import:old.csv:2026-01-05\"},\n"
        "  {\"date\":\"2026-01-05\",\"name\":\"Pebble Kart\",\"seconds\":60,\"source\":\"console\",\"title_id\":\"0100ddddeeeeffff\"}\n ]\n}\n");
    put(archive, "notes.txt", "not a year");
}

// The answer, message by message, into the store; `lose_after`: the link drops after that many.
static unsigned pump(SyncGaSend *send, SyncGaStore *s, unsigned lose_after, uint64_t now)
{
    static const SyncGaAccount accounts[] = { { UID_ANA, "Ana" } };
    char msg[4096];
    unsigned sent = 0;
    for (size_t n; (n = sync_ga_send_next(send, &work, archive, accounts, 1, msg, sizeof(msg))) != 0;) {
        CHECK(n <= SYNC_GA_MSG_MAX && msg[n] == '\0');
        if (++sent > lose_after) break;
        sync_ga_store_days(s, &work, msg, n, now);
        if (sync_ga_store_fold_due(s, now)) CHECK(sync_ga_store_fold(s, &work, "", now));
    }
    return sent;
}

static void test_history(void)
{
    fresh();
    write_archive();
    SyncGaStore s;
    sync_ga_store_open(&s, root, B, 1000);
    char doc[256];
    CHECK(sync_ga_store_want(&s, doc, sizeof(doc)) == 0);   // nothing asked without PlayGuard's choice
    CHECK(!sync_ga_store_plan(&s, SyncGaMode_Retained, "", false, true, 1000));
    CHECK(sync_ga_store_plan(&s, SyncGaMode_All, "", false, true, 1000));
    CHECK(s.index.state == SyncGaAsk_Asking && s.index.seq == 1 && s.want_dirty);
    CHECK(!sync_ga_store_plan(&s, SyncGaMode_All, "", false, true, 2000));   // asked once
    size_t n = sync_ga_store_want(&s, doc, sizeof(doc));
    CHECK(n && !strcmp(doc, "{\"schema\":1,\"seq\":1,\"from\":null,\"after\":null,\"until\":null}"));

    SyncGaWant want;
    SyncGaSend send;
    CHECK(sync_ga_want_parse(&want, doc, n));
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.active && send.of == 4);   // four days; the imported row is not the console's own
    // The link drops after two days: they are put away, the rest is asked again from there.
    CHECK(pump(&send, &s, 2, 3000) == 3);
    CHECK(s.index.state == SyncGaAsk_Receiving && s.index.got == 2 && s.index.of == 4);
    CHECK(sync_ga_store_fold(&s, &work, "", 4000));
    CHECK(!strcmp(s.index.through, "2025-12-31") && !strcmp(s.index.first, "2025-12-30"));
    CHECK(!sync_ga_store_plan(&s, SyncGaMode_All, "", false, true, 5000));   // not stalled yet
    CHECK(sync_ga_store_plan(&s, SyncGaMode_All, "", false, true, 3000 + SYNC_GA_STALL_MS));
    n = sync_ga_store_want(&s, doc, sizeof(doc));
    CHECK(n && strstr(doc, "\"seq\":2") && strstr(doc, "\"after\":\"2025-12-31\""));
    CHECK(sync_ga_want_parse(&want, doc, n));
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.of == 2);
    CHECK(pump(&send, &s, 99, 200000) == 3 && !send.active);   // two days and "done"
    CHECK(s.index.state == SyncGaAsk_Done && s.index.floor_done && !s.index.floor[0]);
    CHECK(sync_ga_store_want(&s, doc, sizeof(doc)) == 0 && s.want_dirty);   // the request leaves the broker
    CHECK(!sync_ga_store_plan(&s, SyncGaMode_All, "", true, true, 300000));   // everything was answered: not asked again
    CHECK(!sync_ga_store_plan(&s, SyncGaMode_From, "2026-01-01", true, true, 300000));

    const char *y = get(peer_dir(), "2025.json");
    if (!CHECK(y != NULL)) return;
    CHECK(count(y, "\"date\":") == 3 && strstr(y, "\"name\":\"Star Meadow\"") && !strstr(y, "via"));
    // The account's id came with its nickname.
    CHECK(strstr(y, "{\"date\":\"2025-12-30\",\"title_id\":\"0100aaaabbbbcccc\",\"name\":\"Star Meadow\",\"account\":\"Ana\",\"uid\":\"" UID_ANA "\",\"seconds\":900}"));
    y = get(peer_dir(), "2026.json");
    CHECK(y && count(y, "\"date\":") == 2 && !strstr(y, "Old Save"));
    // From the first day sent to the last: the days without play in between are known as such.
    CHECK(s.index.n_covered == 1 && !strcmp(s.index.covered[0].from, "2025-12-30") && !strcmp(s.index.covered[0].to, "2026-01-05"));
    CHECK(sync_ga_index_covers(&s.index, "2026-01-03") && !sync_ga_index_covers(&s.index, "2026-01-06"));

    // A message of another request, or once it is over, changes nothing.
    const char *stray = "{\"schema\":1,\"seq\":9,\"date\":\"2026-01-06\",\"page\":0,\"rows\":[{\"name\":\"x\",\"seconds\":5}],\"last\":true}";
    CHECK(sync_ga_store_days(&s, &work, stray, strlen(stray), 300000) == SyncGaDays_Ignored && s.pending_days == 0);

    // The broker's version of a day held from the history is passed over; a new day is taken.
    const char *d = day_doc("2026-01-05", 9999);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 300000));
    d = day_doc("2026-01-06", 120);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 300000));
    CHECK(sync_ga_store_fold(&s, &work, "", 310000));
    y = get(peer_dir(), "2026.json");
    CHECK(y && !strstr(y, "9999") && strstr(y, "\"name\":\"Pebble Kart\",\"seconds\":60") && count(y, "\"date\":\"2026-01-06\"") == 3);
    CHECK(s.index.state == SyncGaAsk_Done);   // the next day: nothing was missed

    // Keeping less erases the older days, and the year that has nothing left.
    CHECK(sync_ga_store_trim(&s, &work, "2026-01-05"));
    CHECK(!get(peer_dir(), "2025.json"));
    y = get(peer_dir(), "2026.json");
    CHECK(y && !strstr(y, "2026-01-02") && strstr(y, "2026-01-05") && strstr(y, "2026-01-06"));
    CHECK(!strcmp(s.index.covered[0].from, "2026-01-05") && !strcmp(s.index.kept_from, "2026-01-05") && !strcmp(s.index.floor, "2026-01-05"));
    CHECK(!sync_ga_store_trim(&s, &work, "2026-01-05"));
    // Asking for more again starts a new request, from the day wanted.
    CHECK(sync_ga_store_trim(&s, &work, "2025-12-31"));
    CHECK(sync_ga_store_plan(&s, SyncGaMode_From, "2025-12-31", false, true, 400000));
    n = sync_ga_store_want(&s, doc, sizeof(doc));
    CHECK(n && strstr(doc, "\"from\":\"2025-12-31\"") && strstr(doc, "\"after\":null"));
    CHECK(sync_ga_want_parse(&want, doc, n));
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.of == 3 && pump(&send, &s, 99, 500000) == 4);
    y = get(peer_dir(), "2025.json");
    CHECK(y && count(y, "\"date\":") == 1 && strstr(y, "2025-12-31"));
    // The history replaces what the broker had given of the same day.
    y = get(peer_dir(), "2026.json");
    CHECK(y && count(y, "\"date\":\"2026-01-05\"") == 1 && count(y, "\"date\":\"2026-01-02\"") == 1);
    // Wanting less than what is asked drops the request.
    CHECK(sync_ga_store_plan(&s, SyncGaMode_All, "", false, true, 600000) && s.index.state == SyncGaAsk_Asking);
    CHECK(sync_ga_store_plan(&s, SyncGaMode_Retained, "", false, true, 600000) && s.index.state == SyncGaAsk_Idle);
    CHECK(sync_ga_store_want(&s, doc, sizeof(doc)) == 0);
}

static void test_pages_and_rewrite(void)
{
    fresh();
    // A day with more games than one message holds, then a short one.
    char path[256];
    snprintf(path, sizeof(path), "%s/2026.json", archive);
    FILE *f = wopen(path, false);
    REQUIRE(f != NULL);
    fputs("{\n \"schema\": 1,\n \"source\": \"PlayGuard\",\n \"rows\": [", f);
    for (int i = 0; i < 90; i++)
        fprintf(f, "%s\n  {\"date\":\"2026-03-05\",\"name\":\"A fairly long game name number %03d\",\"seconds\":%d,\"source\":\"console\",\"title_id\":\"0100aaaabbbb%04x\"}",
                i ? "," : "", i, 60 + i, i);
    fputs(",\n  {\"date\":\"2026-03-06\",\"name\":\"Pebble Kart\",\"seconds\":60,\"source\":\"console\",\"title_id\":\"0100ddddeeeeffff\"}\n ]\n}\n", f);
    fclose(f);

    SyncGaStore s;
    sync_ga_store_open(&s, root, B, 1000);
    CHECK(sync_ga_store_plan(&s, SyncGaMode_From, "2026-01-01", false, true, 1000));
    char doc[256], msg[4096];
    SyncGaWant want;
    SyncGaSend send;
    CHECK(sync_ga_want_parse(&want, doc, sync_ga_store_want(&s, doc, sizeof(doc))));
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.of == 2);
    unsigned pages = 0, days = 0;
    size_t largest = 0;
    for (size_t n; (n = sync_ga_send_next(&send, &work, archive, NULL, 0, msg, sizeof(msg))) != 0;) {
        if (n > largest) largest = n;
        const SyncGaDays what = sync_ga_store_days(&s, &work, msg, n, 2000);
        pages += what == SyncGaDays_Page;
        days += what == SyncGaDays_Day;
        // PlayGuard writes its history again while it is sent: nothing is sent twice or lost.
        if (pages == 1 && what == SyncGaDays_Page) {
            f = wopen(path, true);
            REQUIRE(f != NULL);
            fputs("\n", f);
            fclose(f);
        }
    }
    CHECK(pages >= 2 && days == 2 && largest <= SYNC_GA_MSG_MAX && largest > SYNC_GA_MSG_MAX / 2);
    CHECK(s.index.state == SyncGaAsk_Done && sync_ga_store_fold(&s, &work, "2026-01-01", 3000));
    const char *y = get(peer_dir(), "2026.json");
    CHECK(y && count(y, "\"date\":\"2026-03-05\"") == 90 && count(y, "\"date\":\"2026-03-06\"") == 1);
    CHECK(y && strstr(y, "number 000") && strstr(y, "number 089"));
    CHECK(!get(peer_dir(), "day.part") && !strcmp(s.index.floor, "2026-01-01"));

    // A page that comes without the one before: the day is not kept in part.
    SyncGaStore t;
    sync_ga_store_erase(root, B);
    sync_ga_store_open(&t, root, B, 1000);
    CHECK(sync_ga_store_plan(&t, SyncGaMode_All, "", false, true, 1000));
    const char *p1 = "{\"schema\":1,\"seq\":1,\"date\":\"2026-03-05\",\"page\":1,\"n\":1,\"of\":1,\"rows\":[{\"name\":\"x\",\"seconds\":5}],\"last\":true}";
    CHECK(sync_ga_store_days(&t, &work, p1, strlen(p1), 2000) == SyncGaDays_Ignored && t.pending_days == 0);
    // An answer that says no: nothing is taken, and it is asked again when the console is back.
    const char *no = "{\"schema\":1,\"seq\":1,\"done\":true,\"refused\":true}";
    CHECK(sync_ga_store_days(&t, &work, no, strlen(no), 3000) == SyncGaDays_Refused && t.index.state == SyncGaAsk_Refused && !t.index.floor_done);
    CHECK(!sync_ga_store_plan(&t, SyncGaMode_All, "", false, true, 4000));
    CHECK(sync_ga_store_plan(&t, SyncGaMode_All, "", true, true, 5000) && t.index.seq == 2);
    char refuse[96];
    CHECK(sync_ga_send_refuse(1, refuse, sizeof(refuse)) && !strcmp(refuse, no));
}

static void test_missed_days(void)
{
    fresh();
    SyncGaStore s;
    sync_ga_store_open(&s, root, B, 1000);
    const char *d = day_doc("2026-11-01", 60);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 1000) && sync_ga_store_fold(&s, &work, "", 7000));
    CHECK(s.index.state == SyncGaAsk_Idle);
    // This console was away a month: the broker only has the last days of the other one.
    d = day_doc("2026-12-02", 60);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 8000));
    d = day_doc("2026-12-01", 60);
    CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 8000) && sync_ga_store_fold(&s, &work, "", 20000));
    CHECK(s.index.state == SyncGaAsk_Asking && s.index.gap && !strcmp(s.index.from, "2026-11-02") && !strcmp(s.index.until, "2026-11-30"));
    CHECK(s.index.n_covered == 2 && !sync_ga_index_covers(&s.index, "2026-11-15"));   // a hole, never "nothing played"
    char doc[256];
    CHECK(sync_ga_store_want(&s, doc, sizeof(doc)) && strstr(doc, "\"from\":\"2026-11-02\"") && strstr(doc, "\"until\":\"2026-11-30\""));
    put(archive, "2026.json",
        "{\n \"schema\": 1,\n \"source\": \"PlayGuard\",\n \"rows\": [\n"
        "  {\"date\":\"2026-11-01\",\"name\":\"Star Meadow\",\"seconds\":61,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"date\":\"2026-11-10\",\"name\":\"Star Meadow\",\"seconds\":62,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"date\":\"2026-11-20\",\"name\":\"Star Meadow\",\"seconds\":63,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"},\n"
        "  {\"date\":\"2026-12-01\",\"name\":\"Star Meadow\",\"seconds\":64,\"source\":\"console\",\"title_id\":\"0100aaaabbbbcccc\"}\n ]\n}\n");
    SyncGaWant want;
    SyncGaSend send;
    CHECK(sync_ga_want_parse(&want, doc, strlen(doc)));
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.of == 2 && pump(&send, &s, 99, 30000) == 3);   // only the days between
    CHECK(s.index.state == SyncGaAsk_Done && !s.index.floor_done);   // the days missed, not the history chosen
    const char *y = get(peer_dir(), "2026.json");
    CHECK(y && strstr(y, "\"seconds\":62") && strstr(y, "\"seconds\":63") && !strstr(y, "\"seconds\":61") && !strstr(y, "\"seconds\":64"));
    CHECK(sync_ga_index_covers(&s.index, "2026-11-15") && !sync_ga_index_covers(&s.index, "2026-11-25"));
}

// ---- the files and their schema rule ----

static void test_files(void)
{
    fresh();
    SyncGaStore s;
    sync_ga_store_open(&s, root, B, 1000);
    // A year file with keys of a later version, in its head and in a row: kept as written.
    put(peer_dir(), "2026.json",
        "{\n \"schema\": 1,\n \"source\": \"console:" B "\",\n \"later\": {\"a\": 1},\n \"rows\": [\n"
        "  {\"date\":\"2026-12-01\",\"title_id\":\"0100aaaabbbbcccc\",\"seconds\":5,\"via\":\"broker\",\"mood\":\"calm\"}\n ]\n}\n");
    // One of a newer schema: never written over, its days are not put away.
    const char *newer = "{\n \"schema\": 2,\n \"rows\": [\n  {\"date\":\"2025-12-01\",\"title_id\":\"0100aaaabbbbcccc\",\"seconds\":5}\n ]\n}\n";
    put(peer_dir(), "2025.json", newer);
    // A damaged one: put aside, the year starts again.
    put(peer_dir(), "2024.json", "garbage, not a file written here");
    static const char *const DATES[] = { "2026-12-02", "2025-12-02", "2024-12-02" };
    for (size_t i = 0; i < 3; i++) {
        const char *d = day_doc(DATES[i], 60);
        CHECK(sync_ga_store_day(&s, &work, d, strlen(d), 1000));
    }
    CHECK(sync_ga_store_fold(&s, &work, "", 7000));
    const char *y = get(peer_dir(), "2026.json");
    CHECK(y && strstr(y, "\"later\": {\"a\": 1}") && strstr(y, "\"mood\":\"calm\"") && count(y, "\"date\":") == 4);
    CHECK(get(peer_dir(), "2025.json") && !strcmp(file_text, newer));
    CHECK(!sync_ga_index_covers(&s.index, "2025-12-02") && sync_ga_index_covers(&s.index, "2026-12-02"));
    CHECK(get(peer_dir(), "2024.json.bad") && !strcmp(file_text, "garbage, not a file written here"));
    y = get(peer_dir(), "2024.json");
    CHECK(y && count(y, "\"date\":\"2024-12-02\"") == 3);

    // A day cut short on the card (fewer rows than its marker told) is not put away.
    put(peer_dir(), "pending.jsonl", "{\"day\":\"2026-12-03\",\"rows\":2,\"via\":\"history\"}\n{\"date\":\"2026-12-03\",\"name\":\"x\",\"seconds\":5}\n");
    SyncGaStore again;
    sync_ga_store_open(&again, root, B, 9000);
    CHECK(again.pending_days && sync_ga_store_fold(&again, &work, "", 20000));
    y = get(peer_dir(), "2026.json");
    CHECK(y && !strstr(y, "2026-12-03") && !sync_ga_index_covers(&again.index, "2026-12-03") && again.pending_days == 0);

    // An index of a newer version: the store is left alone, nothing is taken.
    const char *idx = "{\"schema\":2,\"covered\":[]}";
    put(peer_dir(), "index.json", idx);
    SyncGaStore closed;
    sync_ga_store_open(&closed, root, B, 30000);
    const char *d = day_doc("2026-12-04", 60);
    CHECK(!sync_ga_store_usable(&closed) && !sync_ga_store_day(&closed, &work, d, strlen(d), 30000));
    CHECK(!sync_ga_store_plan(&closed, SyncGaMode_All, "", false, true, 30000) && !sync_ga_store_save(&closed));
    CHECK(get(peer_dir(), "index.json") && !strcmp(file_text, idx));

    // No history on the answering console: an answer all the same, with nothing in it.
    SyncGaWant want = { .seq = 4 };
    SyncGaSend send;
    char msg[512];
    sync_ga_send_start(&send, &work, archive, A, &want);
    CHECK(send.of == 0 && sync_ga_send_next(&send, &work, archive, NULL, 0, msg, sizeof(msg)));
    CHECK(!strcmp(msg, "{\"schema\":1,\"seq\":4,\"done\":true,\"n\":0,\"of\":0,\"first\":null,\"through\":null}") && !send.active);
    CHECK(sync_ga_send_next(&send, &work, archive, NULL, 0, msg, sizeof(msg)) == 0);
}

int main(void)
{
    test_rows();
    test_choices();
    test_want();
    test_index();
    test_broker_days();
    test_history();
    test_pages_and_rewrite();
    test_missed_days();
    test_files();
    return CHECK_DONE("group_activity: all tests passed");
}
