// agent_home: whether PlayGuard's folder is at its new place, through every
// step of its move.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <fcntl.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "agent_home.h"
#include "../check.h"

static char root[64];

static const char *at(const char *rel)
{
    static char path[2][192];
    static int i;
    i ^= 1;
    snprintf(path[i], sizeof(path[i]), "%s%s", root, rel);
    return path[i];
}

static void dir(const char *rel) { REQUIRE(mkdir(at(rel), 0700) == 0); }

static void file(const char *rel)
{
    const int fd = open(at(rel), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    REQUIRE(fd >= 0);
    REQUIRE(write(fd, "schema=1\n", 9) == 9);
    close(fd);
}

static void move(const char *from, const char *to) { REQUIRE(rename(at(from), at(to)) == 0); }

static bool pending(const char *name)
{
    const char *p = agent_home_pending(root);
    return name ? p && !strcmp(p, name) : p == NULL;
}

static void card(void)
{
    strcpy(root, "/tmp/agent-home-XXXXXX");
    REQUIRE(mkdtemp(root) != NULL);
    strcat(root, "/");
    dir("config");
}

int main(void)
{
    // A new card, and one that only has the new folder.
    card();
    CHECK(pending(NULL));
    dir("config/boreale");
    dir("config/boreale/playguard");
    file("config/boreale/playguard/sync.conf");
    CHECK(pending(NULL));

    // PlayGuard's move, one rename at a time: cut anywhere, the agent waits.
    card();
    dir("config/playguard");
    dir("config/playguard/nand");
    dir("config/playguard/sync");
    file("config/playguard/sync/profiles.txt");
    file("config/playguard/sync.conf");
    CHECK(pending("sync.conf"));
    dir("config/boreale");
    dir("config/boreale/playguard");   // made, nothing in it yet
    CHECK(pending("sync.conf"));
    dir("config/boreale/playguard/sync");
    move("config/playguard/sync.conf", "config/boreale/playguard/sync.conf");
    CHECK(pending("nand"));
    move("config/playguard/nand", "config/boreale/playguard/nand");
    CHECK(pending("sync/profiles.txt"));
    move("config/playguard/sync/profiles.txt", "config/boreale/playguard/sync/profiles.txt");
    CHECK(pending(NULL));

    // What an earlier version wrote again after the move changes nothing, nor
    // do its journals.
    dir("config/playguard/nand");
    file("config/playguard/sync.conf");
    dir("config/playguard/logs");
    CHECK(pending(NULL));

    // A write of sync.conf cut before its last rename, on either side.
    card();
    dir("config/playguard");
    file("config/playguard/sync.conf.tmp");
    CHECK(pending("sync.conf"));
    dir("config/boreale");
    dir("config/boreale/playguard");
    move("config/playguard/sync.conf.tmp", "config/boreale/playguard/sync.conf");
    CHECK(pending(NULL));

    // Only what is not the agent's left behind: nothing to wait for.
    card();
    dir("config/playguard");
    dir("config/playguard/logs");
    file("config/playguard/other.txt");
    CHECK(pending(NULL));

    CHECK_DONE("home: all checks passed");
}
