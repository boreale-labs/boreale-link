// The table of who plays on the linked consoles (sync_people): the schema
// rule (absent, newer, unknown keys), the changes PlayGuard makes, and which
// of two consoles' tables wins.
#include <string.h>

#include "../check.h"
#include "sync_people.h"

#define A  "0a0a0a0a"
#define B  "0b0b0b0b"
#define U1 "11111111111111111111111111111111"
#define U2 "22222222222222222222222222222222"
#define U3 "33333333333333333333333333333333"

static BlJTok toks[SYNC_PEOPLE_TOKENS];

static SyncPeople parse(const char *text)
{
    SyncPeople p;
    sync_people_parse(&p, text, text ? strlen(text) : 0, toks, SYNC_PEOPLE_TOKENS);
    return p;
}

static const char DOC[] =
    "{\"schema\":1,\"group\":\"7f3a9c21\",\"rev\":3,\"by\":\"" A "\",\"colour\":\"blue\",\"people\":["
    "{\"id\":\"p1\",\"name\":\"Ana \\\"A\\\"\",\"age\":8,\"accounts\":["
    "{\"console\":\"" A "\",\"uid\":\"" U1 "\",\"seen\":true},{\"console\":\"" B "\",\"uid\":\"" U2 "\"}]}]}";

static void test_absent_and_newer(void)
{
    SyncPeople p = parse(NULL);
    CHECK(!p.valid && !p.newer && !p.n_people);
    p = parse("not json");
    CHECK(!p.valid && !p.newer);
    p = parse("{\"schema\":2,\"people\":[]}");
    CHECK(!p.valid && p.newer);
    char out[256];
    size_t n = 1;
    CHECK(!sync_people_rewrite(NULL, 0, &p, toks, SYNC_PEOPLE_TOKENS, out, sizeof(out), &n) && n == 0);
    SyncPeople mine = parse(DOC);
    static const char NEWER[] = "{\"schema\":9}";
    CHECK(!sync_people_rewrite(NEWER, strlen(NEWER), &mine, toks, SYNC_PEOPLE_TOKENS, out, sizeof(out), &n));
}

static void test_parse_and_keep(void)
{
    SyncPeople p = parse(DOC);
    CHECK(p.valid && p.rev == 3 && !strcmp(p.group, "7f3a9c21") && !strcmp(p.by, A));
    CHECK(p.n_people == 1 && p.n_accounts == 2 && !strcmp(p.people[0].name, "Ana \"A\""));
    CHECK(sync_people_of(&p, A, U1) == 0 && sync_people_of(&p, B, U2) == 0 && sync_people_of(&p, B, U1) == -1);
    char out[SYNC_PEOPLE_FILE_MAX];
    size_t n = 0;
    REQUIRE(sync_people_rewrite(DOC, strlen(DOC), &p, toks, SYNC_PEOPLE_TOKENS, out, sizeof(out), &n));
    CHECK(strstr(out, "\"colour\":\"blue\"") && strstr(out, "\"age\":8") && strstr(out, "\"seen\":true"));
    SyncPeople again = parse(out);
    CHECK(again.n_accounts == 2 && !strcmp(again.people[0].name, "Ana \"A\""));
    // An account twice, a person without a usable account: once, and not at all.
    p = parse("{\"schema\":1,\"rev\":1,\"people\":[{\"id\":\"p1\",\"accounts\":[{\"console\":\"" A "\",\"uid\":\"" U1 "\"}]},"
              "{\"id\":\"p2\",\"accounts\":[{\"console\":\"" A "\",\"uid\":\"" U1 "\"},{\"console\":\"x\",\"uid\":\"y\"}]}]}");
    CHECK(p.n_people == 1 && p.n_accounts == 1);
}

static void test_changes(void)
{
    SyncPeople p;
    sync_people_clear(&p);
    CHECK(sync_people_put(&p, "p1", "Ana", A, U1) && sync_people_put(&p, "p1", "Other", B, U2));
    CHECK(!sync_people_put(&p, "p1", "Ana", A, U1));   // already so
    CHECK(p.n_people == 1 && !strcmp(p.people[0].name, "Ana"));
    CHECK(sync_people_put(&p, "p2", "Ben", B, U3) && p.n_people == 2);
    // Moved to another person: the one left with none goes.
    CHECK(sync_people_put(&p, "p2", "Ben", A, U1) && sync_people_put(&p, "p2", "Ben", B, U2));
    CHECK(p.n_people == 1 && !strcmp(p.people[0].id, "p2") && p.n_accounts == 3 && sync_people_of(&p, A, U1) == 0);
    CHECK(sync_people_remove(&p, A, U1) && !sync_people_remove(&p, A, U1));
    CHECK(sync_people_forget(&p, B) && p.n_people == 0 && p.n_accounts == 0);
    CHECK(!sync_people_forget(&p, B));
    CHECK(!sync_people_put(&p, "p1", "Ana", "nope", U1) && !sync_people_put(&p, "p1", "Ana", A, "short"));
}

static void test_takes(void)
{
    SyncPeople mine = parse(DOC), theirs = parse(DOC), none;
    sync_people_clear(&none);
    CHECK(!sync_people_takes(&mine, &theirs, "7f3a9c21"));   // the same
    CHECK(sync_people_takes(&none, &theirs, "7f3a9c21"));
    CHECK(!sync_people_takes(&none, &theirs, "other") && !sync_people_takes(&none, &theirs, ""));
    theirs.rev = 4;
    CHECK(sync_people_takes(&mine, &theirs, "7f3a9c21"));
    theirs.rev = 2;
    CHECK(!sync_people_takes(&mine, &theirs, "7f3a9c21"));
    // The same revision written on two consoles: the lower id wins, on both.
    sync_people_stamp(&mine, "7f3a9c21", B);
    theirs = mine;
    snprintf(theirs.by, sizeof(theirs.by), "%s", A);
    CHECK(sync_people_takes(&mine, &theirs, "7f3a9c21") && !sync_people_takes(&theirs, &mine, "7f3a9c21"));
    // A table left from another group gives way, whatever its revision.
    mine.rev = 90;
    snprintf(mine.group, sizeof(mine.group), "old");
    CHECK(sync_people_takes(&mine, &theirs, "7f3a9c21"));
}

// Eight consoles of eight accounts, with long names, still fit the file and
// the tokens.
static void test_full(void)
{
    SyncPeople p;
    sync_people_clear(&p);
    for (int c = 0; c < 8; c++)
        for (int a = 0; a < 8; a++) {
            char console[9], uid[33], id[17], name[33];
            snprintf(console, sizeof(console), "0000000%x", c);
            snprintf(uid, sizeof(uid), "%032x", a + 1);
            snprintf(id, sizeof(id), "%08x", a + 1);
            snprintf(name, sizeof(name), "An account name of thirty bytes");
            CHECK(sync_people_put(&p, id, name, console, uid));
        }
    CHECK(!sync_people_put(&p, "more", "x", A, U1));
    sync_people_stamp(&p, "7f3a9c21", A);
    static char out[SYNC_PEOPLE_FILE_MAX];
    size_t n = 0;
    REQUIRE(sync_people_rewrite(NULL, 0, &p, toks, SYNC_PEOPLE_TOKENS, out, sizeof(out), &n));
    SyncPeople again = parse(out);
    CHECK(again.n_accounts == SYNC_PEOPLE_ACCOUNTS_MAX && again.n_people == 8);
}

int main(void)
{
    test_absent_and_newer();
    test_parse_and_keep();
    test_changes();
    test_takes();
    test_full();
    return CHECK_DONE("people: all tests passed");
}
