// sync_group: the consoles linked to this one. The document and its schema
// rule (absent, newer, unknown key), the file written again, the link asked
// for and confirmed on both consoles, the ways it ends, and what is kept of
// the other consoles.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "sync_group.h"

#define A "0a0a0a0a"   // the living room's console
#define B "0b0b0b0b"   // the bedroom's
#define C "0c0c0c0c"

static SyncGroup parse(const char *text)
{
    SyncGroup g;
    sync_group_parse(&g, text, strlen(text));
    return g;
}

// ---- the document ----

static void test_parse(void)
{
    SyncGroup g = parse("{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":4,\"reserved_min\":120,\"sync\":[\"limits\",\"bedtime\",\"limits\"],"
                        "\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"},{\"id\":\"" C "\",\"state\":\"asked\"}],"
                        "\"name\":\"Living room\",\"model\":\"switch2\"}");
    CHECK(g.valid && !g.newer);
    CHECK(!strcmp(g.id, "7f3a9c21") && g.rev == 4 && g.reserved_min == 120);
    CHECK(g.n_sync == 2 && !strcmp(g.sync[0], "limits") && !strcmp(g.sync[1], "bedtime"));   // a word twice counts once
    CHECK(g.n_members == 2 && !strcmp(g.members[0].id, B) && g.members[0].state == SyncMember_Linked);
    CHECK(g.members[1].state == SyncMember_Asked);
    CHECK(!strcmp(g.name, "Living room") && !strcmp(g.model, "switch2"));
    CHECK(sync_group_active(&g) && !sync_group_empty(&g));
    CHECK(sync_group_member(&g, C) && !sync_group_member(&g, A));
}

static void test_absent(void)
{
    SyncGroup g;
    sync_group_parse(&g, "", 0);
    CHECK(!g.valid && !g.newer && sync_group_empty(&g) && !sync_group_active(&g));
    sync_group_parse(&g, NULL, 0);
    CHECK(!g.valid);
    g = parse("not json");
    CHECK(!g.valid && !g.newer);
    g = parse("[1,2]");
    CHECK(!g.valid);
    g = parse("{\"schema\":\"one\",\"id\":\"g1\"}");
    CHECK(!g.valid);
    // No schema said is schema 1, like the other files.
    g = parse("{\"id\":\"g1\",\"members\":[]}");
    CHECK(g.valid && !strcmp(g.id, "g1"));
    // A card without a group.
    g = parse("{\"schema\":1,\"name\":\"Bedroom\",\"model\":\"icosa\",\"id\":null,\"rev\":0,\"reserved_min\":0,\"sync\":[],\"members\":[]}");
    CHECK(g.valid && !g.id[0] && !sync_group_active(&g) && sync_group_empty(&g) && !strcmp(g.name, "Bedroom"));
}

static void test_newer(void)
{
    const char *text = "{\"schema\":2,\"id\":\"g1\",\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}";
    SyncGroup g = parse(text);
    CHECK(!g.valid && g.newer);
    CHECK(sync_group_empty(&g) && !sync_group_active(&g));   // nothing was read
    // Never written over, nor changed by this version.
    char out[SYNC_GROUP_FILE_MAX];
    size_t n = 99;
    SyncGroup mine = parse("{\"schema\":1,\"id\":\"g1\",\"members\":[{\"id\":\"" C "\",\"state\":\"asked\"}]}");
    CHECK(!sync_group_rewrite(text, strlen(text), &mine, out, sizeof(out), &n) && n == 0);
    CHECK(!sync_group_ask(&g, A, C, "g9") && !sync_group_leave(&g, A, B) && !sync_group_set_reserved(&g, 60));
}

static void test_unknown(void)
{
    // Keys and values of a later version are skipped, one by one.
    SyncGroup g = parse("{\"schema\":1,\"later\":{\"deep\":[1,2,{\"x\":null}]},\"id\":\"g1\",\"rev\":\"seven\",\"reserved_min\":5000,"
                        "\"sync\":[\"limits\",7,\"Not A Word\",\"bedtime\"],"
                        "\"members\":[{\"id\":\"" B "\",\"state\":\"linked\",\"share_min\":45},"
                        "{\"id\":\"" C "\",\"state\":\"paused\"},{\"id\":\"XYZ\",\"state\":\"linked\"},7,"
                        "{\"state\":\"linked\"},{\"id\":\"" B "\",\"state\":\"left\"}]}");
    CHECK(g.valid && !strcmp(g.id, "g1"));
    CHECK(g.rev == 0);                           // not a number: as if not said
    CHECK(g.reserved_min == SYNC_GROUP_QUOTA_MAX);  // a day at most
    CHECK(g.n_sync == 2 && !strcmp(g.sync[1], "bedtime"));
    // One member read: an unknown state, a bad id, no id and a second entry of the same console are skipped alone.
    CHECK(g.n_members == 1 && !strcmp(g.members[0].id, B) && g.members[0].state == SyncMember_Linked);
    // A bad group id is no group, the rest stands.
    g = parse("{\"schema\":1,\"id\":\"Has Spaces\",\"members\":[{\"id\":\"" B "\",\"state\":\"left\"}]}");
    CHECK(g.valid && !g.id[0] && g.n_members == 1 && !sync_group_active(&g));
    // More members than a group holds: the first ones.
    char big[1024] = "{\"schema\":1,\"id\":\"g1\",\"members\":[";
    for (int i = 0; i < 9; i++) {
        char one[64];
        snprintf(one, sizeof(one), "%s{\"id\":\"0000000%d\",\"state\":\"asked\"}", i ? "," : "", i);
        strcat(big, one);
    }
    strcat(big, "]}");
    g = parse(big);
    CHECK(g.valid && g.n_members == SYNC_GROUP_MEMBERS_MAX);
}

static void test_words(void)
{
    CHECK(sync_group_console_ok(A) && !sync_group_console_ok("0A0A0A0A") && !sync_group_console_ok("0a0a0a0") &&
          !sync_group_console_ok("0a0a0a0a0") && !sync_group_console_ok(NULL) && !sync_group_console_ok("0a0a/a0a"));
    CHECK(sync_group_id_ok("7f3a9c21") && sync_group_id_ok("home_1-a") && !sync_group_id_ok("") && !sync_group_id_ok("a b") &&
          !sync_group_id_ok("0123456789abcdefg") && sync_group_id_ok("0123456789abcdef"));
    CHECK(sync_group_word_ok("limits") && !sync_group_word_ok("Limits") && !sync_group_word_ok("a\"b"));
    CHECK(!strcmp(sync_member_state_name(SyncMember_Left), "left") && !strcmp(sync_peer_status_name(SyncPeer_Request), "request"));
    CHECK(!strcmp(sync_group_event_name(SyncGroupEvent_Dissolved), "dissolved"));
}

// ---- group.json written again ----

static void test_rewrite(void)
{
    char out[SYNC_GROUP_FILE_MAX];
    size_t n = 0;
    // A first file.
    SyncGroup g;
    sync_group_clear(&g);
    CHECK(sync_group_ask(&g, A, B, "g1") && g.valid);
    CHECK(sync_group_rewrite(NULL, 0, &g, out, sizeof(out), &n) && n == strlen(out));
    CHECK(!strcmp(out, "{\"schema\":1,\"id\":\"g1\",\"rev\":0,\"members\":[{\"id\":\"" B "\",\"state\":\"asked\"}]}\n"));
    SyncGroup back = parse(out);
    CHECK(back.valid && !memcmp(&back, &g, sizeof(g)));

    // What a later version wrote is kept as written: keys, a member's own keys,
    // a member in a state not known here. The states change, a member dropped goes.
    const char *file = "{\"schema\":1,\"later\":{\"a\":[1,2]},\"id\":\"g1\",\"rev\":2,\"reserved_min\":90,\"sync\":[\"limits\"],"
                       "\"members\":[{\"id\":\"" B "\",\"note\":\"x\",\"state\":\"asked\",\"share_min\":45},"
                       "{\"id\":\"" C "\",\"state\":\"paused\"},{\"id\":\"0d0d0d0d\",\"state\":\"linked\"}],\"tail\":\"kept\"}";
    g = parse(file);
    CHECK(g.valid && g.n_members == 2);
    g.members[0].state = SyncMember_Linked;       // B accepted
    CHECK(sync_group_leave(&g, A, "0d0d0d0d"));
    CHECK(sync_group_set_reserved(&g, 120) && g.rev == 3);
    CHECK(sync_group_rewrite(file, strlen(file), &g, out, sizeof(out), &n));
    CHECK(!strcmp(out, "{\"schema\":1,\"later\":{\"a\":[1,2]},\"id\":\"g1\",\"rev\":3,\"reserved_min\":120,\"sync\":[\"limits\"],"
                       "\"members\":[{\"id\":\"" B "\",\"note\":\"x\",\"state\":\"linked\",\"share_min\":45},"
                       "{\"id\":\"" C "\",\"state\":\"paused\"},{\"id\":\"0d0d0d0d\",\"state\":\"left\"}],\"tail\":\"kept\"}\n"));
    // A member removed leaves the file; a new one is added; the quota and the categories removed go.
    g = parse(out);
    g.members[1] = g.members[0];   // only B left in the list
    g.n_members = 1;
    CHECK(sync_group_ask(&g, A, "0e0e0e0e", NULL));
    CHECK(sync_group_set_reserved(&g, 0) && sync_group_set_sync(&g, NULL, 0));
    CHECK(sync_group_rewrite(out, strlen(out), &g, out + 0, 0, &n) == false);   // no room
    char next[SYNC_GROUP_FILE_MAX];
    CHECK(sync_group_rewrite(out, strlen(out), &g, next, sizeof(next), &n));
    CHECK(!strcmp(next, "{\"schema\":1,\"later\":{\"a\":[1,2]},\"id\":\"g1\",\"rev\":5,"
                        "\"members\":[{\"id\":\"" B "\",\"note\":\"x\",\"state\":\"linked\",\"share_min\":45},"
                        "{\"id\":\"" C "\",\"state\":\"paused\"},{\"id\":\"0e0e0e0e\",\"state\":\"asked\"}],\"tail\":\"kept\"}\n"));
    // An empty group is not a file: it is removed instead. A buffer too small writes nothing.
    sync_group_clear(&g);
    CHECK(!sync_group_rewrite(next, strlen(next), &g, out, sizeof(out), &n));
    g = parse(next);
    char small[40];
    CHECK(!sync_group_rewrite(next, strlen(next), &g, small, sizeof(small), &n) && n == 0 && small[0] == '\0');
    // A file that is not JSON is as if absent: written anew.
    CHECK(sync_group_rewrite("garbage", 7, &g, out, sizeof(out), &n));
    back = parse(out);
    CHECK(back.valid && back.n_members == 2 && !strcmp(back.id, "g1"));
}

// ---- the link, on both consoles ----

// What console `who` publishes, read by the other one.
static void publish(SyncGroupPeers *to, const SyncGroup *to_mine, const char *to_id, const SyncGroup *from, const char *from_id,
                    const char *name)
{
    char card[SYNC_GROUP_FILE_MAX];
    const size_t n = sync_group_card_build(from, name, "switch2", NULL, card, sizeof(card));
    CHECK(n > 0);
    sync_group_peers_card(to, to_mine, to_id, from_id, card, n);
}

static void test_link_confirmed_on_both(void)
{
    SyncGroup a, b;
    SyncGroupPeers pa, pb;
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    sync_group_clear(&a);
    sync_group_clear(&b);
    sync_group_peers_clear(&pa);
    sync_group_peers_clear(&pb);

    // Both are on the broker, with no group: each sees the other, nothing more.
    publish(&pb, &b, B, &a, A, "Living room");
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_status(&a, A, &pa, B) == SyncPeer_Seen && sync_group_status(&b, B, &pb, A) == SyncPeer_Seen);
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && sync_group_settle(&b, B, &pb, ev) == 0);

    // A asks (its parent, behind the PIN). Nothing is linked yet, on either side.
    CHECK(sync_group_ask(&a, A, B, "7f3a9c21"));
    CHECK(!sync_group_ask(&a, A, B, "other"));             // already asked
    CHECK(!sync_group_ask(&a, A, A, "other"));             // not itself
    CHECK(!sync_group_active(&a));
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_status(&a, A, &pa, B) == SyncPeer_Waiting);
    CHECK(sync_group_status(&b, B, &pb, A) == SyncPeer_Request);
    // B's agent does nothing with a request: only its parent can accept.
    CHECK(sync_group_settle(&b, B, &pb, ev) == 0 && sync_group_empty(&b));
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && a.members[0].state == SyncMember_Asked);

    // B accepts: it joins A's group.
    CHECK(sync_group_accept(&b, B, A, &sync_group_peer(&pb, A)->group));
    CHECK(!strcmp(b.id, "7f3a9c21") && b.members[0].state == SyncMember_Linked && sync_group_active(&b));
    CHECK(!sync_group_accept(&b, B, A, &sync_group_peer(&pb, A)->group));   // once
    CHECK(sync_group_settle(&b, B, &pb, ev) == 0);          // A's card asks: B stays linked
    publish(&pa, &a, A, &b, B, "Bedroom");
    // A's agent sees it: linked on both.
    CHECK(sync_group_settle(&a, A, &pa, ev) == 1 && ev[0].kind == SyncGroupEvent_Linked && !strcmp(ev[0].console, B));
    CHECK(a.members[0].state == SyncMember_Linked && sync_group_active(&a));
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_settle(&b, B, &pb, ev) == 0 && sync_group_settle(&a, A, &pa, ev) == 0);
    CHECK(sync_group_status(&a, A, &pa, B) == SyncPeer_Linked && sync_group_status(&b, B, &pb, A) == SyncPeer_Linked);
    char ids[SYNC_GROUP_MEMBERS_MAX][SYNC_ID_LEN + 1];
    CHECK(sync_group_followed(&a, ids) == 1 && !strcmp(ids[0], B));

    // The quota set on A goes to B with its revision; the same revision changes nothing.
    CHECK(sync_group_set_reserved(&a, 120) && a.rev == 1);
    CHECK(!sync_group_set_reserved(&a, 120) && !sync_group_set_reserved(&a, 2000));
    const char words[2][SYNC_GROUP_WORD_MAX] = { "limits", "bedtime" };
    CHECK(sync_group_set_sync(&a, words, 2) && a.rev == 2 && !sync_group_set_sync(&a, words, 2));
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_settle(&b, B, &pb, ev) == 1 && ev[0].kind == SyncGroupEvent_Settings && !strcmp(ev[0].console, A));
    CHECK(b.reserved_min == 120 && b.rev == 2 && b.n_sync == 2 && !strcmp(b.sync[1], "bedtime"));
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0);
    b.reserved_min = 90;   // changed on B without a new revision (a hand edit): nobody takes it
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && a.reserved_min == 120);
    b.reserved_min = 120;

    // B unlinks. A drops it on the word of B's card, then B's `left` entry goes.
    CHECK(sync_group_leave(&b, B, A) && !sync_group_leave(&b, B, A));
    CHECK(!sync_group_active(&b) && sync_group_status(&b, B, &pb, A) == SyncPeer_Left);
    CHECK(sync_group_settle(&b, B, &pb, ev) == 0);          // A still lists it: the entry waits
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 2 && ev[0].kind == SyncGroupEvent_Unlinked && ev[1].kind == SyncGroupEvent_Dissolved);
    CHECK(sync_group_empty(&a) && !a.id[0] && !a.reserved_min && !a.rev && !a.n_sync);
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_settle(&b, B, &pb, ev) == 2 && ev[0].kind == SyncGroupEvent_Forgotten && ev[1].kind == SyncGroupEvent_Dissolved);
    CHECK(sync_group_empty(&b) && !b.id[0]);
    CHECK(sync_group_status(&a, A, &pa, B) == SyncPeer_Seen);
}

static void test_refused_and_taken_back(void)
{
    SyncGroup a, b;
    SyncGroupPeers pa, pb;
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    sync_group_clear(&a);
    sync_group_clear(&b);
    sync_group_peers_clear(&pa);
    sync_group_peers_clear(&pb);
    CHECK(sync_group_ask(&a, A, B, "g1"));
    publish(&pb, &b, B, &a, A, "Living room");
    // B refuses: a `left` entry, without a group of its own.
    CHECK(sync_group_leave(&b, B, A) && !b.id[0]);
    CHECK(sync_group_status(&b, B, &pb, A) == SyncPeer_Left);   // not shown as a request again
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 2 && ev[0].kind == SyncGroupEvent_Refused && ev[1].kind == SyncGroupEvent_Dissolved);
    CHECK(sync_group_empty(&a));
    // The agent marks it: the view tells the console that asked it was refused.
    char view[SYNC_GROUP_FILE_MAX];
    CHECK(sync_group_view_build(&a, A, &pa, NULL, view, sizeof(view)) && !strstr(view, "refused"));
    sync_group_peers_refused(&pa, B);
    CHECK(sync_group_view_build(&a, A, &pa, NULL, view, sizeof(view)) && strstr(view, "\"refused\":true"));
    // It stays once B has forgotten its `left` entry, and through a prune.
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_settle(&b, B, &pb, ev) == 1 && ev[0].kind == SyncGroupEvent_Forgotten && sync_group_empty(&b));
    publish(&pa, &a, A, &b, B, "Bedroom");
    sync_group_peers_prune(&pa, &a);
    CHECK(sync_group_peer(&pa, B)->refused);
    // B asking later ends it, for good: the request withdrawn, nothing comes back.
    SyncGroup b2 = b;
    SyncGroupPeers pa2 = pa;
    CHECK(sync_group_ask(&b2, B, A, "g9"));
    publish(&pa2, &a, A, &b2, B, "Bedroom");
    CHECK(!sync_group_peer(&pa2, B)->refused);
    // So does asking it again from here.
    SyncGroup a2 = a;
    pa2 = pa;
    CHECK(sync_group_ask(&a2, A, B, "g8"));
    sync_group_peers_prune(&pa2, &a2);
    CHECK(!sync_group_peer(&pa2, B)->refused);
    // A console never seen: nothing to mark.
    sync_group_peers_refused(&pa, C);
    CHECK(!sync_group_peer(&pa, C));

    // A asks again and takes the request back before B answers.
    CHECK(sync_group_ask(&a, A, B, "g2"));
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_status(&b, B, &pb, A) == SyncPeer_Request);
    CHECK(sync_group_leave(&a, A, B));
    publish(&pb, &b, B, &a, A, "Living room");
    CHECK(sync_group_status(&b, B, &pb, A) == SyncPeer_Seen);
    CHECK(!sync_group_accept(&b, B, A, &sync_group_peer(&pb, A)->group));   // nothing to accept any more
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 2 && ev[0].kind == SyncGroupEvent_Forgotten && sync_group_empty(&a));
    // A `left` entry asked again becomes a request again.
    CHECK(sync_group_leave(&a, A, B) && sync_group_ask(&a, A, B, "g3") && a.members[0].state == SyncMember_Asked);
}

static void test_nothing_unlinks_without_a_card(void)
{
    SyncGroup a = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":3,\"reserved_min\":60,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"},"
                        "{\"id\":\"" C "\",\"state\":\"asked\"}]}");
    SyncGroupPeers pa;
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    sync_group_peers_clear(&pa);
    // Nothing seen of B (a broker that lost its retained messages, B asleep): linked it stays.
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && a.n_members == 2);
    // B's card cleared, unreadable, or of a newer schema: nothing is known, nothing changes.
    const char *card = "{\"schema\":1,\"id\":\"g1\",\"rev\":3,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    CHECK(sync_group_peers_card(&pa, &a, A, B, card, strlen(card)));
    CHECK(!sync_group_peers_card(&pa, &a, A, B, card, strlen(card)));   // the same card again is no news
    CHECK(sync_group_peers_card(&pa, &a, A, B, "", 0));
    CHECK(sync_group_peer(&pa, B) && !sync_group_peer(&pa, B)->card);   // a member keeps its slot
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0);
    const char *newer = "{\"schema\":2,\"id\":\"g1\",\"members\":[]}";
    CHECK(!sync_group_peers_card(&pa, &a, A, B, newer, strlen(newer)));
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && a.n_members == 2);
    CHECK(sync_group_peers_card(&pa, &a, A, B, card, strlen(card)));
    CHECK(sync_group_peers_card(&pa, &a, A, B, newer, strlen(newer)) && !sync_group_peer(&pa, B)->card);
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && a.n_members == 2);
    // A card that is read and no longer names this console does unlink.
    const char *gone = "{\"schema\":1,\"name\":\"Bedroom\",\"members\":[]}";
    CHECK(sync_group_peers_card(&pa, &a, A, B, gone, strlen(gone)));
    CHECK(sync_group_settle(&a, A, &pa, ev) == 1 && ev[0].kind == SyncGroupEvent_Unlinked && a.n_members == 1);
    CHECK(a.id[0] && a.reserved_min == 60);   // C is still asked: the group's id and settings stay
    // A member linked under another group id is not this group's.
    a = parse("{\"schema\":1,\"id\":\"g1\",\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    const char *other = "{\"schema\":1,\"id\":\"g2\",\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    sync_group_peers_card(&pa, &a, A, B, other, strlen(other));
    CHECK(sync_group_settle(&a, A, &pa, ev) == 2 && ev[0].kind == SyncGroupEvent_Unlinked && sync_group_empty(&a));
    // A stranger never gets in on its own word: its card says "linked", this console lists nobody.
    sync_group_clear(&a);
    a.valid = true;
    sync_group_peers_card(&pa, &a, A, B, card, strlen(card));
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && sync_group_empty(&a));
    CHECK(sync_group_status(&a, A, &pa, B) == SyncPeer_Seen);
    // Its own id, or a bad one, is no other console.
    CHECK(!sync_group_peers_card(&pa, &a, A, A, card, strlen(card)) && !sync_group_peers_card(&pa, &a, A, "nothexid", card, strlen(card)));
}

static void test_accept_rules(void)
{
    // Two requests crossing under two group ids: nobody is linked until one accepts the other's.
    SyncGroup a, b;
    SyncGroupPeers pa, pb;
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    sync_group_clear(&a);
    sync_group_clear(&b);
    sync_group_peers_clear(&pa);
    sync_group_peers_clear(&pb);
    CHECK(sync_group_ask(&a, A, B, "ga") && sync_group_ask(&b, B, A, "gb"));
    publish(&pb, &b, B, &a, A, "Living room");
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 0 && sync_group_settle(&b, B, &pb, ev) == 0);
    CHECK(a.members[0].state == SyncMember_Asked && b.members[0].state == SyncMember_Asked);
    CHECK(sync_group_accept(&b, B, A, &sync_group_peer(&pb, A)->group) && !strcmp(b.id, "ga"));
    publish(&pa, &a, A, &b, B, "Bedroom");
    CHECK(sync_group_settle(&a, A, &pa, ev) == 1 && ev[0].kind == SyncGroupEvent_Linked);

    // A console linked in a group cannot accept another group's request: it leaves first.
    SyncGroup c;
    SyncGroupPeers pc;
    sync_group_clear(&c);
    sync_group_peers_clear(&pc);
    CHECK(sync_group_ask(&c, C, A, "gc"));
    publish(&pa, &a, A, &c, C, "Kitchen");
    CHECK(sync_group_status(&a, A, &pa, C) == SyncPeer_Request);
    CHECK(!sync_group_accept(&a, A, C, &sync_group_peer(&pa, C)->group) && !strcmp(a.id, "ga"));
    // The other way round works: A, in its group, asks C, which accepts and joins "ga".
    CHECK(sync_group_leave(&c, C, A));
    CHECK(sync_group_ask(&a, A, C, NULL) && !strcmp(a.id, "ga"));
    publish(&pc, &c, C, &a, A, "Living room");
    CHECK(sync_group_accept(&c, C, A, &sync_group_peer(&pc, A)->group) && !strcmp(c.id, "ga") && c.members[0].state == SyncMember_Linked);
    // A bad card, or one that does not ask, is not accepted.
    SyncGroup none;
    sync_group_clear(&none);
    CHECK(!sync_group_accept(&b, B, C, &none) && !sync_group_accept(&b, B, C, NULL));
    // No room for an eighth other console.
    SyncGroup full;
    sync_group_clear(&full);
    for (int i = 0; i < SYNC_GROUP_MEMBERS_MAX; i++) {
        char id[SYNC_ID_LEN + 1];
        snprintf(id, sizeof(id), "1000000%d", i);
        CHECK(sync_group_ask(&full, A, id, "gf"));
    }
    CHECK(!sync_group_ask(&full, A, B, NULL) && !sync_group_leave(&full, A, B));
}

// ---- the other consoles ----

static void test_peers(void)
{
    SyncGroup mine = parse("{\"schema\":1,\"id\":\"g1\",\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    SyncGroupPeers p;
    sync_group_peers_clear(&p);
    static BlJTok toks[512];
    // The availability and the state of a member; a stranger's are not kept.
    CHECK(sync_group_peers_availability(&p, &mine, A, B, "online", 6, 700) && sync_group_peer(&p, B)->online == 1);
    CHECK(!sync_group_peers_availability(&p, &mine, A, B, "online", 6, 800) && sync_group_peer(&p, B)->online_at_ms == 700);   // since when
    CHECK(sync_group_peers_availability(&p, &mine, A, B, "offline", 7, 700) && sync_group_peer(&p, B)->online == 0);
    CHECK(!sync_group_peers_availability(&p, &mine, A, C, "online", 6, 700) && !sync_group_peer(&p, C));
    const char *state = "{\"schema\":1,\"source\":\"agent\",\"ts\":1767000000,\"local_date\":\"2026-12-29\",\"weekday\":2,"
                        "\"console\":{\"nested\":{\"used_min\":999}},"
                        "\"timer\":{\"limits_min\":[60,60,60,60,60,60,60],\"limit_today_min\":60,\"remaining_min\":25,\"used_min\":35},"
                        "\"activity_today\":{\"used_min\":37,\"now\":\"game\"},\"profiles\":[]}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 512, 5000));
    const SyncGroupPeer *q = sync_group_peer(&p, B);
    CHECK(q->state_ok && q->state_ts == 1767000000 && !strcmp(q->local_date, "2026-12-29"));
    CHECK(q->used_min == 35 && q->limit_today_min == 60 && q->remaining_min == 25 && q->activity_min == 37 && q->state_at_ms == 5000);
    CHECK(!sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 512, 9000));   // the same again: only when it came moves
    CHECK(sync_group_peer(&p, B)->state_at_ms == 9000);
    CHECK(!sync_group_peers_state(&p, &mine, A, C, state, strlen(state), toks, 512, 5000));   // not a member
    // Values not known are -1; a newer schema, or a document too large for the tokens, is not known at all.
    const char *nulls = "{\"schema\":1,\"ts\":1767000060,\"local_date\":null,\"timer\":{\"limit_today_min\":null,\"used_min\":null},\"activity_today\":{\"used_min\":null}}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, nulls, strlen(nulls), toks, 512, 1));
    q = sync_group_peer(&p, B);
    CHECK(q->state_ok && q->used_min == -1 && q->limit_today_min == -1 && q->remaining_min == -1 && q->activity_min == -1 && !q->local_date[0]);
    const char *later = "{\"schema\":2,\"ts\":1,\"timer\":{\"used_min\":5}}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, later, strlen(later), toks, 512, 1) && !sync_group_peer(&p, B)->state_ok);
    CHECK(sync_group_peer(&p, B)->used_min == -1);
    CHECK(sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 512, 1));
    CHECK(sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 8, 1) && !sync_group_peer(&p, B)->state_ok);
    CHECK(sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 512, 1));
    CHECK(sync_group_peers_state(&p, &mine, A, B, "", 0, toks, 512, 1) && !sync_group_peer(&p, B)->state_ok);
    // Unlinking erases what the console had told; its card stays. A linked one keeps everything.
    CHECK(sync_group_peers_state(&p, &mine, A, B, state, strlen(state), toks, 512, 1));
    const char *b_card = "{\"schema\":1,\"name\":\"Bedroom\",\"members\":[]}";
    CHECK(sync_group_peers_card(&p, &mine, A, B, b_card, strlen(b_card)));
    CHECK(!sync_group_peers_prune(&p, &mine) && sync_group_peer(&p, B)->used_min == 35);
    SyncGroup alone = mine;
    alone.members[0].state = SyncMember_Left;
    CHECK(sync_group_peers_prune(&p, &alone) && !sync_group_peers_prune(&p, &alone));
    q = sync_group_peer(&p, B);
    CHECK(q && q->card && !strcmp(q->group.name, "Bedroom") && !q->state_ok && q->used_min == -1 && q->online == -1 && !q->state_ts && !q->local_date[0]);
    CHECK(sync_group_peers_availability(&p, &mine, A, B, "online", 6, 700));
    // The broker gone: who is online is not known.
    CHECK(sync_group_peers_link_lost(&p, 900) && sync_group_peer(&p, B)->online == -1 && sync_group_peer(&p, B)->online_at_ms == 900 &&
          !sync_group_peers_link_lost(&p, 950) && sync_group_peer(&p, B)->online_at_ms == 900);

    // A full table: strangers fill it, a console that asks takes a stranger's place, a member too; one more stranger is left out.
    sync_group_peers_clear(&p);
    const char *plain = "{\"schema\":1,\"name\":\"Other\",\"members\":[]}";
    for (int i = 0; i < SYNC_GROUP_PEERS_MAX; i++) {
        char id[SYNC_ID_LEN + 1];
        snprintf(id, sizeof(id), "2000000%d", i);
        CHECK(sync_group_peers_card(&p, &mine, A, id, plain, strlen(plain)));
    }
    CHECK(sync_group_peers_count(&p) == SYNC_GROUP_PEERS_MAX);
    CHECK(!sync_group_peers_card(&p, &mine, A, "2000000a", plain, strlen(plain)));
    const char *asks = "{\"schema\":1,\"id\":\"g7\",\"members\":[{\"id\":\"" A "\",\"state\":\"asked\"}]}";
    CHECK(sync_group_peers_card(&p, &mine, A, C, asks, strlen(asks)) && sync_group_status(&mine, A, &p, C) == SyncPeer_Request);
    CHECK(sync_group_peers_availability(&p, &mine, A, B, "online", 6, 700) && sync_group_peer(&p, B));
    CHECK(sync_group_peers_count(&p) == SYNC_GROUP_PEERS_MAX && sync_group_peer(&p, C));
    // A stranger whose card is cleared leaves the table.
    CHECK(sync_group_peers_card(&p, &mine, A, "20000007", "", 0) && !sync_group_peer(&p, "20000007"));
    CHECK(sync_group_peers_count(&p) == SYNC_GROUP_PEERS_MAX - 1);
}

static void test_card_and_view(void)
{
    char out[SYNC_GROUP_FILE_MAX];
    // No group: the card still says who the console is.
    size_t n = sync_group_card_build(NULL, "Léa's \"Switch\"", "switch2", NULL, out, sizeof(out));
    CHECK(n && !strcmp(out, "{\"schema\":1,\"name\":\"Léa's \\\"Switch\\\"\",\"model\":\"switch2\",\"id\":null,\"rev\":0,\"offline_cap_min\":null,\"reserved_min\":0,\"extra_min\":0,\"extra_date\":null,\"sync\":[],\"time\":null,\"members\":[]}"));
    SyncGroup back = parse(out);
    CHECK(back.valid && !strcmp(back.name, "Léa's \"Switch\"") && sync_group_empty(&back));
    n = sync_group_card_build(NULL, NULL, "", NULL, out, sizeof(out));
    CHECK(n && strstr(out, "\"name\":null,\"model\":null"));
    SyncGroup mine = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"reserved_min\":120,\"sync\":[\"all\"],\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"},"
                           "{\"id\":\"" C "\",\"state\":\"asked\"}]}");
    n = sync_group_card_build(&mine, "Living room", "icosa", NULL, out, sizeof(out));
    CHECK(n && !strcmp(out, "{\"schema\":1,\"name\":\"Living room\",\"model\":\"icosa\",\"id\":\"g1\",\"rev\":2,\"offline_cap_min\":null,\"reserved_min\":120,\"extra_min\":0,\"extra_date\":null,\"sync\":[\"all\"],\"time\":null,"
                            "\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"},{\"id\":\"" C "\",\"state\":\"asked\"}]}"));
    back = parse(out);
    CHECK(back.valid && back.n_members == 2 && back.reserved_min == 120 && !strcmp(back.sync[0], "all"));
    // The play-time settings this console tells ride in the card, in a group only; group.json never holds them.
    SyncTime told;
    sync_time_clear(&told);
    told.set = true;
    told.rev = 7;
    for (int d = 0; d < 7; d++) told.days[d] = (uint16_t)(d == 0 || d == 6 ? 120 : 60);
    told.week_first_day = 1;
    n = sync_group_card_build(&mine, "Living room", "icosa", &told, out, sizeof(out));
    CHECK(n && strstr(out, "\"time\":{\"rev\":7,\"days\":[120,60,60,60,60,60,120],\"week_budget_min\":0,\"week_first_day\":1,\"breaks\":null,\"bedtime\":null},\"members\""));
    back = parse(out);
    CHECK(back.valid && back.time.set && back.time.rev == 7 && back.time.days[6] == 120 && back.time.bed == -1);
    CHECK(sync_group_card_build(NULL, "Living room", "icosa", &told, out, sizeof(out)) && strstr(out, "\"time\":null"));
    // A `time` this version cannot read is one not told; the card itself stands.
    back = parse("{\"schema\":1,\"id\":\"g1\",\"time\":{\"rev\":3,\"days\":[1,2,3]},\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    CHECK(back.valid && back.n_members == 1 && !back.time.set);
    // The quota of the builds before the day's limit was shared is dropped when the file is written again.
    {
        const char *old = "{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"quota_min\":120,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}";
        SyncGroup o = parse(old);
        char again[256];
        size_t m = 0;
        CHECK(o.valid && sync_group_rewrite(old, strlen(old), &o, again, sizeof(again), &m));
        CHECK(!strstr(again, "quota_min") && strstr(again, "\"later\":1"));
    }
    char tiny[32];
    CHECK(sync_group_card_build(&mine, "Living room", "icosa", NULL, tiny, sizeof(tiny)) == 0);

    // The view: the consoles seen, what each is to this one, and the members never seen.
    SyncGroupPeers p;
    sync_group_peers_clear(&p);
    const char *b_card = "{\"schema\":1,\"name\":\"Bedroom\",\"model\":\"switch2\",\"id\":\"g1\",\"rev\":2,\"reserved_min\":120,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}";
    const char *d_card = "{\"schema\":1,\"name\":\"Kitchen\",\"id\":\"g9\",\"reserved_min\":45,\"members\":[{\"id\":\"" A "\",\"state\":\"asked\"}]}";
    const char *e_card = "{\"schema\":1,\"name\":\"Attic\",\"members\":[]}";
    sync_group_peers_card(&p, &mine, A, B, b_card, strlen(b_card));
    sync_group_peers_card(&p, &mine, A, "0d0d0d0d", d_card, strlen(d_card));
    sync_group_peers_card(&p, &mine, A, "0e0e0e0e", e_card, strlen(e_card));
    sync_group_peers_availability(&p, &mine, A, B, "online", 6, 700);
    n = sync_group_view_build(&mine, A, &p, NULL, out, sizeof(out));
    CHECK(n && !strcmp(out,
                       "{\"schema\":1,\"console\":\"" A "\",\"id\":\"g1\",\"rev\":2,\"offline_cap_min\":null,\"reserved_min\":120,\"extra_min\":0,\"extra_date\":null,\"sync\":[\"all\"],\"time\":null,\"active\":true,\"consoles\":["
                       "{\"id\":\"" B "\",\"name\":\"Bedroom\",\"model\":\"switch2\",\"status\":\"linked\",\"online\":true,\"group\":\"g1\",\"time_rev\":null},"
                       "{\"id\":\"0d0d0d0d\",\"name\":\"Kitchen\",\"model\":null,\"status\":\"request\",\"online\":null,\"group\":\"g9\",\"time_rev\":null},"
                       "{\"id\":\"0e0e0e0e\",\"name\":\"Attic\",\"model\":null,\"status\":\"seen\",\"online\":null,\"group\":null,\"time_rev\":null},"
                       "{\"id\":\"" C "\",\"name\":null,\"model\":null,\"status\":\"waiting\",\"online\":null,\"group\":null,\"time_rev\":null}]}"));
    SyncGroup none;
    sync_group_clear(&none);
    sync_group_peers_clear(&p);
    n = sync_group_view_build(&none, A, &p, NULL, out, sizeof(out));
    CHECK(n && !strcmp(out, "{\"schema\":1,\"console\":\"" A "\",\"id\":null,\"rev\":0,\"offline_cap_min\":null,\"reserved_min\":0,\"extra_min\":0,\"extra_date\":null,\"sync\":[],\"time\":null,\"active\":false,\"consoles\":[]}"));
    CHECK(sync_group_view_build(&mine, A, &p, NULL, tiny, sizeof(tiny)) == 0);
}

// The offline buffer and the reserved part: the group's settings, like the quota.
static void test_buffer_and_reserved(void)
{
    char out[SYNC_GROUP_FILE_MAX];
    size_t n = 0;
    SyncGroup g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    CHECK(!g.cap_set && sync_group_offline_cap(&g) == SYNC_GROUP_OFFLINE_CAP_DEFAULT && g.reserved_min == 0);
    CHECK(sync_group_offline_cap(NULL) == SYNC_GROUP_OFFLINE_CAP_DEFAULT);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"offline_cap_min\":0,\"reserved_min\":45,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    CHECK(g.cap_set && sync_group_offline_cap(&g) == 0 && g.reserved_min == 45);
    // Out of range is held to a day; what is not a number of minutes is not said.
    g = parse("{\"schema\":1,\"id\":\"g1\",\"offline_cap_min\":5000,\"reserved_min\":5000,\"members\":[]}");
    CHECK(g.cap_set && g.offline_cap_min == SYNC_GROUP_QUOTA_MAX && g.reserved_min == SYNC_GROUP_QUOTA_MAX);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"offline_cap_min\":\"long\",\"reserved_min\":-3,\"members\":[]}");
    CHECK(g.valid && !g.cap_set && g.reserved_min == 0);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"offline_cap_min\":null,\"members\":[]}");   // as a card without one says it
    CHECK(g.valid && !g.cap_set);

    // Each change is a revision; the same value is none.
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    CHECK(sync_group_set_offline_cap(&g, 15) && g.rev == 3 && g.cap_set);   // said, even at the default
    CHECK(!sync_group_set_offline_cap(&g, 15) && g.rev == 3);
    CHECK(sync_group_set_offline_cap(&g, 30) && g.rev == 4);
    CHECK(!sync_group_set_offline_cap(&g, SYNC_GROUP_QUOTA_MAX + 1));
    CHECK(sync_group_set_reserved(&g, 45) && g.rev == 5 && !sync_group_set_reserved(&g, 45));
    CHECK(!sync_group_set_reserved(&g, SYNC_GROUP_QUOTA_MAX + 1));
    SyncGroup none;
    sync_group_clear(&none);
    CHECK(!sync_group_set_offline_cap(&none, 30) && !sync_group_set_reserved(&none, 30));   // no group

    // Written, read back, and the unknown key kept.
    const char *file = "{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}";
    CHECK(sync_group_rewrite(file, strlen(file), &g, out, sizeof(out), &n));
    CHECK(!strcmp(out, "{\"schema\":1,\"id\":\"g1\",\"rev\":5,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}],"
                       "\"offline_cap_min\":30,\"reserved_min\":45}\n"));
    SyncGroup back = parse(out);
    CHECK(back.valid && !memcmp(&back, &g, sizeof(g)));
    // In place when the file has them; gone when the group no longer says them.
    char again[SYNC_GROUP_FILE_MAX];
    CHECK(sync_group_set_reserved(&g, 0) && sync_group_set_offline_cap(&g, 0));
    CHECK(sync_group_rewrite(out, n, &g, again, sizeof(again), &n));
    CHECK(!strcmp(again, "{\"schema\":1,\"id\":\"g1\",\"rev\":7,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}],"
                         "\"offline_cap_min\":0}\n"));

    // The card carries them, and a console takes them with a member's newer revision.
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":7,\"offline_cap_min\":30,\"reserved_min\":45,\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}");
    n = sync_group_card_build(&g, "Bedroom", "switch2", NULL, out, sizeof(out));
    CHECK(n && strstr(out, "\"offline_cap_min\":30,\"reserved_min\":45,"));
    SyncGroup mine = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    SyncGroupPeers p;
    sync_group_peers_clear(&p);
    sync_group_peers_card(&p, &mine, A, B, out, n);
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    CHECK(sync_group_settle(&mine, A, &p, ev) == 1 && ev[0].kind == SyncGroupEvent_Settings);
    CHECK(mine.rev == 7 && mine.cap_set && mine.offline_cap_min == 30 && mine.reserved_min == 45);
    // A newer revision that says no buffer puts the default back.
    g.rev = 8;
    g.cap_set = false;
    g.offline_cap_min = 0;
    n = sync_group_card_build(&g, "Bedroom", "switch2", NULL, out, sizeof(out));
    CHECK(n && strstr(out, "\"offline_cap_min\":null,"));
    sync_group_peers_card(&p, &mine, A, B, out, n);
    CHECK(sync_group_settle(&mine, A, &p, ev) == 1 && mine.rev == 8 && !mine.cap_set && sync_group_offline_cap(&mine) == 15);
    // The group over: nothing of it stays.
    CHECK(sync_group_leave(&mine, A, B));
    const char *left = "{\"schema\":1,\"members\":[]}";
    sync_group_peers_card(&p, &mine, A, B, left, strlen(left));
    CHECK(sync_group_settle(&mine, A, &p, ev) >= 1 && !mine.id[0] && !mine.cap_set && mine.reserved_min == 0);

    // The console's own count of today is read from a member's state.
    mine = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    sync_group_peers_clear(&p);
    BlJTok toks[64];
    const char *st = "{\"schema\":1,\"ts\":5,\"local_date\":\"2026-12-29\",\"timer\":{\"used_min\":30,\"spent_raw_min\":42}}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, st, strlen(st), toks, 64, 100));
    CHECK(sync_group_peer(&p, B)->spent_min == 42 && sync_group_peer(&p, B)->used_min == 30);
    CHECK(!sync_group_peers_state(&p, &mine, A, B, st, strlen(st), toks, 64, 200));
    st = "{\"schema\":1,\"ts\":5,\"local_date\":\"2026-12-29\",\"timer\":{\"used_min\":30,\"spent_raw_min\":43}}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, st, strlen(st), toks, 64, 300) && sync_group_peer(&p, B)->spent_min == 43);
    st = "{\"schema\":1,\"ts\":5,\"local_date\":\"2026-12-29\",\"timer\":{\"used_min\":30,\"spent_raw_min\":null}}";
    CHECK(sync_group_peers_state(&p, &mine, A, B, st, strlen(st), toks, 64, 400) && sync_group_peer(&p, B)->spent_min == -1);
}

// ---- the group's extra time, and the orders ----

#define TODAY     "2026-12-29"
#define YESTERDAY "2026-12-28"

static SyncIntent intent(SyncIntentKind kind, uint16_t minutes)
{
    SyncIntent in;
    memset(&in, 0, sizeof(in));
    in.kind = kind;
    in.minutes = minutes;
    return in;
}

static void test_extra(void)
{
    char out[SYNC_GROUP_FILE_MAX];
    size_t n = 0;
    const char *file = "{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}";
    SyncGroup g = parse(file);
    CHECK(g.extra_min == 0 && !g.extra_date[0] && sync_group_extra(&g, TODAY) == 0 && sync_group_extra(NULL, TODAY) == 0);
    // Given for a day: added up that day, a revision each time.
    CHECK(sync_group_add_extra(&g, TODAY, 30) && g.rev == 3 && g.extra_min == 30 && !strcmp(g.extra_date, TODAY));
    CHECK(sync_group_add_extra(&g, TODAY, 15) && g.rev == 4 && sync_group_extra(&g, TODAY) == 45);
    // Of another day, or a day that is not known: none.
    CHECK(sync_group_extra(&g, YESTERDAY) == 0 && sync_group_extra(&g, "") == 0 && sync_group_extra(&g, NULL) == 0);
    CHECK(sync_group_extra(&g, "2026-12-2") == 0 && sync_group_extra(&g, "29/12/2026") == 0);
    CHECK(!sync_group_add_extra(&g, "", 30) && !sync_group_add_extra(&g, "today", 30) && !sync_group_add_extra(&g, TODAY, 0) && g.rev == 4);
    CHECK(sync_group_date_ok(TODAY) && !sync_group_date_ok("2026-12-29 ") && !sync_group_date_ok(NULL));
    // Written, read back, the unknown key kept.
    CHECK(sync_group_rewrite(file, strlen(file), &g, out, sizeof(out), &n));
    CHECK(!strcmp(out, "{\"schema\":1,\"id\":\"g1\",\"rev\":4,\"later\":1,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}],"
                       "\"extra_min\":45,\"extra_date\":\"" TODAY "\"}\n"));
    SyncGroup back = parse(out);
    CHECK(back.valid && !memcmp(&back, &g, sizeof(g)));
    // A new day replaces the old one's, in place in the file.
    char again[SYNC_GROUP_FILE_MAX];
    CHECK(sync_group_add_extra(&g, "2026-12-30", 20) && g.extra_min == 20 && sync_group_extra(&g, TODAY) == 0);
    CHECK(sync_group_rewrite(out, n, &g, again, sizeof(again), &n));
    CHECK(strstr(again, "\"extra_min\":20,\"extra_date\":\"2026-12-30\"}") && !strstr(again, TODAY));
    // A day holds a day of it at most.
    CHECK(sync_group_add_extra(&g, "2026-12-30", 1440) && g.extra_min == SYNC_GROUP_EXTRA_MAX);
    CHECK(!sync_group_add_extra(&g, "2026-12-30", 5));
    SyncGroup none;
    sync_group_clear(&none);
    CHECK(!sync_group_add_extra(&none, TODAY, 30));

    // What a file may say: minutes without their day, a day without minutes, a date that is not one, are none.
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_min\":30,\"members\":[]}");
    CHECK(g.valid && g.extra_min == 0);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_date\":\"" TODAY "\",\"members\":[]}");
    CHECK(g.valid && g.extra_min == 0 && !g.extra_date[0]);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_min\":30,\"extra_date\":\"tomorrow\",\"members\":[]}");
    CHECK(g.valid && g.extra_min == 0 && !g.extra_date[0]);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_min\":-30,\"extra_date\":\"" TODAY "\",\"members\":[]}");
    CHECK(g.valid && g.extra_min == 0 && !g.extra_date[0]);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_min\":9000,\"extra_date\":\"" TODAY "\",\"members\":[]}");
    CHECK(g.valid && g.extra_min == SYNC_GROUP_EXTRA_MAX);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"extra_min\":null,\"extra_date\":null,\"members\":[]}");   // as a card without one says it
    CHECK(g.valid && g.extra_min == 0);

    // The card carries it, and a console takes it with a member's newer revision: once, whoever gave it.
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":7,\"extra_min\":30,\"extra_date\":\"" TODAY "\",\"members\":[{\"id\":\"" A "\",\"state\":\"linked\"}]}");
    n = sync_group_card_build(&g, "Bedroom", "switch2", NULL, out, sizeof(out));
    CHECK(n && strstr(out, "\"reserved_min\":0,\"extra_min\":30,\"extra_date\":\"" TODAY "\","));
    SyncGroup mine = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":6,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    SyncGroupPeers p;
    sync_group_peers_clear(&p);
    sync_group_peers_card(&p, &mine, A, B, out, n);
    SyncGroupEvent ev[SYNC_GROUP_EVENTS_MAX];
    CHECK(sync_group_settle(&mine, A, &p, ev) == 1 && ev[0].kind == SyncGroupEvent_Settings);
    CHECK(mine.rev == 7 && sync_group_extra(&mine, TODAY) == 30);
    CHECK(sync_group_settle(&mine, A, &p, ev) == 0 && sync_group_extra(&mine, TODAY) == 30);   // the same card again adds nothing
    n = sync_group_view_build(&mine, A, &p, NULL, out, sizeof(out));
    CHECK(n && strstr(out, "\"extra_min\":30,\"extra_date\":\"" TODAY "\","));
    // The group over: nothing of it stays.
    CHECK(sync_group_leave(&mine, A, B));
    const char *left = "{\"schema\":1,\"members\":[]}";
    sync_group_peers_card(&p, &mine, A, B, left, strlen(left));
    CHECK(sync_group_settle(&mine, A, &p, ev) >= 1 && !mine.id[0] && mine.extra_min == 0 && !mine.extra_date[0]);
}

static void test_orders(void)
{
    const char *file = "{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}";
    SyncGroup g = parse(file);
    bool changed = false;
    SyncIntent in = intent(SyncIntent_GroupOfflineCap, 20);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_None && changed && sync_group_offline_cap(&g) == 20 && g.rev == 3);
    // The value it has: done, nothing to save, no revision.
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_None && !changed && g.rev == 3);
    in = intent(SyncIntent_GroupOfflineCap, 0);
    CHECK(sync_group_order(&g, &in, "", &changed) == SyncReason_None && changed && g.cap_set && sync_group_offline_cap(&g) == 0 && g.rev == 4);
    in = intent(SyncIntent_GroupOfflineCap, 15);   // the default, said: a setting like another
    CHECK(sync_group_order(&g, &in, NULL, &changed) == SyncReason_None && changed && g.rev == 5);
    in = intent(SyncIntent_GroupBonusTime, 30);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_None && changed && sync_group_extra(&g, TODAY) == 30 && g.rev == 6);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_None && changed && sync_group_extra(&g, TODAY) == 60 && g.rev == 7);
    CHECK(sync_group_order(&g, &in, TODAY, NULL) == SyncReason_None && sync_group_extra(&g, TODAY) == 90);
    // Who is in the group is never an order's: the members are as they were.
    CHECK(g.n_members == 1 && g.members[0].state == SyncMember_Linked && !strcmp(g.id, "g1"));

    // Refused, and the group untouched each time.
    const SyncGroup was = g;
    in = intent(SyncIntent_GroupBonusTime, 30);
    CHECK(sync_group_order(&g, &in, "", &changed) == SyncReason_ClockUnknown && !changed);     // the day is not known
    CHECK(sync_group_order(&g, &in, NULL, &changed) == SyncReason_ClockUnknown);
    CHECK(sync_group_order(&g, &in, "2026-13", &changed) == SyncReason_ClockUnknown);
    in = intent(SyncIntent_GroupBonusTime, 0);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_Invalid);
    in = intent(SyncIntent_GroupOfflineCap, 1441);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_OutOfRange);
    in = intent(SyncIntent_BonusTime, 30);   // a console's own extra time is not the group's
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_UnknownEntity);
    in = intent(SyncIntent_WeekBudget, 300);
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_UnknownEntity);
    CHECK(!memcmp(&was, &g, sizeof(g)));
    // The day's extra time at its most.
    in = intent(SyncIntent_GroupBonusTime, 180);
    g.extra_min = SYNC_GROUP_EXTRA_MAX;
    CHECK(sync_group_order(&g, &in, TODAY, &changed) == SyncReason_OutOfRange && !changed && g.rev == was.rev);

    g = was;

    // No group, a request not answered yet, a member that left: an order sets nothing up.
    const SyncIntent quota = intent(SyncIntent_GroupOfflineCap, 60);
    SyncGroup none;
    sync_group_clear(&none);
    CHECK(sync_group_order(&none, &quota, TODAY, &changed) == SyncReason_NoGroup && !changed && !none.valid && none.rev == 0);
    g = parse("{\"schema\":1,\"members\":[]}");
    CHECK(sync_group_order(&g, &quota, TODAY, &changed) == SyncReason_NoGroup);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"asked\"}]}");
    CHECK(sync_group_order(&g, &quota, TODAY, &changed) == SyncReason_NoGroup && g.reserved_min == 0 && g.rev == 2);
    g = parse("{\"schema\":1,\"id\":\"g1\",\"rev\":2,\"members\":[{\"id\":\"" B "\",\"state\":\"left\"}]}");
    CHECK(sync_group_order(&g, &quota, TODAY, &changed) == SyncReason_NoGroup);
    // A newer group.json is not this version's to write.
    g = parse("{\"schema\":2,\"id\":\"g1\",\"rev\":2,\"reserved_min\":120,\"members\":[{\"id\":\"" B "\",\"state\":\"linked\"}]}");
    CHECK(g.newer && sync_group_order(&g, &quota, TODAY, &changed) == SyncReason_Unsupported && !changed);
}

// Extra time a parent gives one linked console is the group's, unless that
// console has nothing to add it to.
static void test_takes_bonus(void)
{
    SyncGroup g;
    const char *text = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"members\":[{\"id\":\"bbbb0002\",\"state\":\"linked\"}]}";
    sync_group_parse(&g, text, strlen(text));
    CHECK(sync_group_takes_bonus(&g, 60, false, false));
    CHECK(sync_group_takes_bonus(&g, 0, false, false));
    CHECK(!sync_group_takes_bonus(&g, 1440, false, false));   // no limit today: nothing shared
    CHECK(!sync_group_takes_bonus(&g, 60, true, false));      // locked: refused as on any console
    CHECK(!sync_group_takes_bonus(&g, 60, false, true));      // stopped for today here: this console's to lift
    const char *asking = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":1,\"members\":[{\"id\":\"bbbb0002\",\"state\":\"asked\"}]}";
    sync_group_parse(&g, asking, strlen(asking));
    CHECK(!sync_group_takes_bonus(&g, 60, false, false));
    sync_group_parse(&g, "", 0);
    CHECK(!sync_group_takes_bonus(&g, 60, false, false));
    const char *newer = "{\"schema\":9,\"id\":\"7f3a9c21\"}";
    sync_group_parse(&g, newer, strlen(newer));
    CHECK(!sync_group_takes_bonus(&g, 60, false, false));
}

// The fullest card there can be (eight consoles, every category, a bedtime for
// each day) is still read whole: the tokens a card is cut into hold it.
static void test_full_card(void)
{
    SyncGroup g;
    char text[1024] = "{\"schema\":1,\"id\":\"7f3a9c21\",\"rev\":9,\"offline_cap_min\":10,\"reserved_min\":5,\"extra_min\":30,\"extra_date\":\"2026-12-30\","
                      "\"sync\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\",\"j\",\"k\",\"l\"],\"members\":[";
    for (int i = 1; i <= SYNC_GROUP_MEMBERS_MAX; i++)
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s{\"id\":\"bbbb000%d\",\"state\":\"linked\"}", i > 1 ? "," : "", i);
    strcat(text, "]}");
    sync_group_parse(&g, text, strlen(text));
    CHECK(g.valid && g.n_members == SYNC_GROUP_MEMBERS_MAX && g.n_sync == SYNC_GROUP_SYNC_MAX);
    SyncTime t;
    sync_time_clear(&t);
    t.set = true;
    t.rev = 4;
    t.breaks = true;
    t.break_interval_min = 30;
    t.break_pause_min = 5;
    uint16_t start[7], end[7];
    for (int d = 0; d < 7; d++) {
        t.days[d] = 1000;
        start[d] = (uint16_t)(1200 + d);
        end[d] = 420;
    }
    sync_time_set_bed_days(&t, 0x7F, start, end);
    t.warn_only = 1;
    t.alarm_off = 0;
    char card[SYNC_GROUP_FILE_MAX];
    const size_t n = sync_group_card_build(&g, "A console with a long name, as long as a name is", "switch2", &t, card, sizeof(card));
    CHECK(n);
    SyncGroup back;
    sync_group_parse(&back, card, n);
    CHECK(back.valid && back.n_members == SYNC_GROUP_MEMBERS_MAX && back.time.set && back.time.alarm_off == 0 && sync_time_same(&back.time, &t));
}

int main(void)
{
    test_parse();
    test_absent();
    test_newer();
    test_unknown();
    test_words();
    test_rewrite();
    test_link_confirmed_on_both();
    test_refused_and_taken_back();
    test_nothing_unlinks_without_a_card();
    test_accept_rules();
    test_peers();
    test_extra();
    test_orders();
    test_card_and_view();
    test_buffer_and_reserved();
    test_takes_bonus();
    test_full_card();
    return CHECK_DONE("group: linked consoles");
}
