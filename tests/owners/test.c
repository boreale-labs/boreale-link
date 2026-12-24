// homebrew_owners.json (sync_owners) and the time it gives to an account
// (playlog_owner_days): a homebrew whose launch opened an account is the
// console's to count, and is never counted a second time.
#include "check.h"

#include <string.h>

#include "playlog.h"
#include "sync_owners.h"

enum { GAME = 1, BREW = 2, OTHER = 3 };
enum { H = 3600, DAY = 86400 };
#define TODAY (10ull * DAY)
#define NOW   (TODAY + 18 * H)

static const uint64_t LEA[2] = { 0x0011223344556677ull, 0x8899AABBCCDDEEFFull };
static const uint64_t TOM[2] = { 0x1111111111111111ull, 0x2222222222222222ull };
static uint64_t g_days[7];

static PlayLogEvent ev(uint64_t app, uint8_t kind, uint64_t at)
{
    return (PlayLogEvent){ app, kind, at, at + 5000, { 0, 0 } };
}

static PlayLogEvent acc(const uint64_t uid[2], uint8_t kind, uint64_t at)
{
    return (PlayLogEvent){ 0, kind, at, at + 5000, { uid[0], uid[1] } };
}

// BREW given to `uid`.
static PlayLogOwners given_to(const uint64_t uid[2])
{
    PlayLogOwners o;
    memset(&o, 0, sizeof(o));
    o.n = o.n_accounts = 1;
    o.ids[0] = BREW;
    o.accounts[0][0] = uid[0];
    o.accounts[0][1] = uid[1];
    return o;
}

// What the agent does: the console's accounts, then the owners' homebrews.
static size_t days(const PlayLogEvent *e, size_t n, const PlayLogOwners *o, PlayLogAccountDays *out, size_t max)
{
    PlayLogEvent scratch[32];
    PlayLogTotal totals[8];
    const size_t a = playlog_account_days(e, n, NOW, g_days, scratch, totals, 8, out, max);
    return playlog_owner_days(e, n, NOW, g_days, o, scratch, totals, 8, out, a, max);
}

static uint32_t of(const PlayLogAccountDays *a, size_t n, const uint64_t uid[2], int k)
{
    uint32_t s = 0;
    for (size_t i = 0; i < n; i++)
        if (a[i].uid[0] == uid[0] && a[i].uid[1] == uid[1]) s += a[i].day_s[k];
    return s;
}

// "Choose a user at launch": the console says who plays.
static void test_never_twice(void)
{
    const PlayLogEvent log[] = {
        ev(0, PlayLogEv_Launch, TODAY + 9 * H), ev(BREW, PlayLogEv_Focus, TODAY + 9 * H),
        acc(LEA, PlayLogEv_AccountOpen, TODAY + 9 * H + 30),   // the picker comes over the homebrew
        ev(BREW, PlayLogEv_Exit, TODAY + 10 * H), acc(LEA, PlayLogEv_AccountClose, TODAY + 10 * H),
    };
    PlayLogAccountDays a[4];
    PlayLogOwners o = given_to(LEA);
    size_t n = days(log, 5, &o, a, 4);
    CHECK(n == 1 && of(a, n, LEA, 0) == H - 30);

    // Given to someone else than the one who was picked: the console's word holds.
    o = given_to(TOM);
    n = days(log, 5, &o, a, 4);
    CHECK(n == 1 && of(a, n, LEA, 0) == H - 30 && of(a, n, TOM, 0) == 0);
}

// The setting changed during the week: each launch counts once, its own way.
static void test_setting_changed(void)
{
    const PlayLogEvent log[] = {
        ev(0, PlayLogEv_Launch, TODAY - 5 * H), ev(BREW, PlayLogEv_Focus, TODAY - 5 * H),
        acc(TOM, PlayLogEv_AccountOpen, TODAY - 5 * H), ev(BREW, PlayLogEv_Exit, TODAY - 3 * H),
        ev(0, PlayLogEv_Launch, TODAY + 9 * H), ev(BREW, PlayLogEv_Focus, TODAY + 9 * H),
        ev(BREW, PlayLogEv_Exit, TODAY + 10 * H),
    };
    PlayLogAccountDays a[4];
    const PlayLogOwners o = given_to(LEA);
    const size_t n = days(log, 7, &o, a, 4);
    CHECK(n == 2);
    CHECK(of(a, n, TOM, 1) == 2 * H && of(a, n, TOM, 0) == 0);
    CHECK(of(a, n, LEA, 0) == H && of(a, n, LEA, 1) == 0);
}

static void test_added(void)
{
    const PlayLogEvent log[] = {
        // Lea's game, then the homebrew over midnight, then one of nobody's.
        ev(0, PlayLogEv_Launch, TODAY - 6 * H), ev(GAME, PlayLogEv_Focus, TODAY - 6 * H),
        acc(LEA, PlayLogEv_AccountOpen, TODAY - 6 * H), ev(GAME, PlayLogEv_Exit, TODAY - 5 * H),
        ev(0, PlayLogEv_Launch, TODAY - H), ev(BREW, PlayLogEv_Focus, TODAY - H), ev(BREW, PlayLogEv_Exit, TODAY + 2 * H),
        ev(0, PlayLogEv_Launch, TODAY + 3 * H), ev(OTHER, PlayLogEv_Focus, TODAY + 3 * H), ev(OTHER, PlayLogEv_Exit, TODAY + 4 * H),
        // In front now: it counts until now.
        ev(0, PlayLogEv_Launch, NOW - 600), ev(BREW, PlayLogEv_Focus, NOW - 600),
    };
    PlayLogAccountDays a[4];
    PlayLogOwners o = given_to(LEA);
    size_t n = days(log, 12, &o, a, 4);
    CHECK(n == 1 && of(a, n, LEA, 0) == 2 * H + 600 && of(a, n, LEA, 1) == 2 * H);

    // An account the log never opened gets its line; with no room left, none.
    o = given_to(TOM);
    n = days(log, 12, &o, a, 4);
    CHECK(n == 2 && of(a, n, TOM, 0) == 2 * H + 600 && of(a, n, TOM, 1) == H && of(a, n, LEA, 1) == H);
    n = days(log, 12, &o, a, 1);
    CHECK(n == 1 && of(a, n, LEA, 1) == H);

    // Nobody owns anything: the console's figures, as they were.
    memset(&o, 0, sizeof(o));
    n = days(log, 12, &o, a, 4);
    CHECK(n == 1 && of(a, n, LEA, 0) == 0 && of(a, n, LEA, 1) == H);
    n = days(log, 12, NULL, a, 4);
    CHECK(n == 1 && of(a, n, LEA, 1) == H);
    // An owned homebrew nobody played this week: no line for its account.
    o = given_to(TOM);
    CHECK(days(log, 4, &o, a, 4) == 1);
}

static SyncOwnersStatus parse(PlayLogOwners *o, const char *text)
{
    BlJTok t[64];
    return sync_owners_parse(o, text, strlen(text), t, 64);
}

#define UID "00112233445566778899AABBCCDDEEFF"

static void test_file(void)
{
    PlayLogOwners o;
    // As PlayGuard writes it, with keys this version does not know.
    CHECK(parse(&o, "{\n  \"later\": [1, {\"a\": 2}],\n  \"schema\": 1,\n  \"titles\": {\n"
                    "    \"0500000000000001\": {\"account\": \"" UID "\", \"since\": 5},\n"
                    "    \"05000000000000AB\": {\"account\": \"11111111111111112222222222222222\"},\n"
                    "    \"05000000000000ac\": {\"account\": \"" UID "\"}\n  }\n}\n") == SyncOwners_Read);
    CHECK(o.n == 3 && o.n_accounts == 2);
    CHECK(o.ids[0] == 0x0500000000000001ull && o.ids[1] == 0x05000000000000ABull && o.ids[2] == 0x05000000000000ACull);
    CHECK(o.who[0] == 0 && o.who[1] == 1 && o.who[2] == 0);
    CHECK(o.accounts[0][0] == LEA[0] && o.accounts[0][1] == LEA[1] && o.accounts[1][0] == TOM[0]);

    // No schema: 1. No titles: nobody.
    CHECK(parse(&o, "{\"titles\":{\"0500000000000001\":{\"account\":\"" UID "\"}}}") == SyncOwners_Read && o.n == 1);
    CHECK(parse(&o, "{\"schema\":1}") == SyncOwners_Read && o.n == 0);

    // An entry that is no title with an account is left out, the others kept.
    CHECK(parse(&o, "{\"schema\":1,\"titles\":{\"05\":{\"account\":\"" UID "\"},\"0000000000000000\":{\"account\":\"" UID "\"},"
                    "\"0500000000000001\":{\"account\":\"short\"},\"0500000000000002\":7,\"0500000000000003\":{},"
                    "\"0500000000000004\":{\"account\":\"00000000000000000000000000000000\"},"
                    "\"0500000000000005\":{\"account\":\"" UID "\"}}}") == SyncOwners_Read);
    CHECK(o.n == 1 && o.ids[0] == 0x0500000000000005ull && o.skipped == 6);
}

static void test_file_refused(void)
{
    PlayLogOwners o;
    CHECK(parse(&o, "{\"titles\":{\"0500000000000001\":{\"account\":\"" UID "\"}},\"schema\":2}") == SyncOwners_Newer && o.n == 0);
    CHECK(parse(&o, "") == SyncOwners_Unreadable && o.n == 0);
    CHECK(parse(&o, "[]") == SyncOwners_Unreadable);
    CHECK(parse(&o, "{\"schema\":\"x\",\"titles\":{}}") == SyncOwners_Unreadable);
    // Cut while it was written.
    CHECK(parse(&o, "{\"schema\":1,\"titles\":{\"0500000000000001\":{\"account\":\"" UID "\"},\"05") == SyncOwners_Unreadable && o.n == 0);
    // More than the reader's tokens.
    BlJTok t[4];
    const char *two = "{\"schema\":1,\"titles\":{\"0500000000000001\":{\"account\":\"" UID "\"}}}";
    CHECK(sync_owners_parse(&o, two, strlen(two), t, 4) == SyncOwners_TooLong && o.n == 0);
}

static char g_long[32768];
static BlJTok g_toks[2048];

// `titles` titles, each its own account's (`accounts` true) or all LEA's.
static SyncOwnersStatus parse_many(PlayLogOwners *o, int titles, bool accounts)
{
    char entry[96];
    strcpy(g_long, "{\"schema\":1,\"titles\":{");
    for (int i = 1; i <= titles; i++) {
        if (accounts) snprintf(entry, sizeof(entry), "%s\"05%014X\":{\"account\":\"%032X\"}", i > 1 ? "," : "", (unsigned)i, (unsigned)i);
        else snprintf(entry, sizeof(entry), "%s\"05%014X\":{\"account\":\"" UID "\"}", i > 1 ? "," : "", (unsigned)i);
        strncat(g_long, entry, sizeof(g_long) - strlen(g_long) - 1);
    }
    strncat(g_long, "}}", sizeof(g_long) - strlen(g_long) - 1);
    return sync_owners_parse(o, g_long, strlen(g_long), g_toks, 2048);
}

// More titles or accounts than kept: the first ones, the others said.
static void test_file_full(void)
{
    PlayLogOwners o;
    CHECK(parse_many(&o, PLAYLOG_OWNED_MAX + 3, false) == SyncOwners_Read);
    CHECK(o.n == PLAYLOG_OWNED_MAX && o.skipped == 3 && o.n_accounts == 1);
    CHECK(parse_many(&o, PLAYLOG_OWNERS_MAX + 1, true) == SyncOwners_Read);
    CHECK(o.n == PLAYLOG_OWNERS_MAX && o.n_accounts == PLAYLOG_OWNERS_MAX && o.skipped == 1);
}

int main(void)
{
    for (int k = 0; k < 7; k++) g_days[k] = TODAY - (uint64_t)k * DAY;
    test_never_twice();
    test_setting_changed();
    test_added();
    test_file();
    test_file_refused();
    test_file_full();
    return CHECK_DONE("owners: file and time OK");
}
