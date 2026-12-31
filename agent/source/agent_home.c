// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_home.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/stat.h>

// What the agent reads and writes over time, each with the name an interrupted
// write may have left it under.
static const struct {
    const char *name, *also;
} MOVED[] = {
    { "sync.conf", "sync.conf.tmp" },   // the link's settings
    { "nand", NULL },                   // each system's history, rules and records
    { "sync/profiles.txt", "sync/profiles.txt.tmp" },
};

// True unless the file is surely not there (or surely there, for `sure`).
static bool look(const char *root, const char *folder, const char *name, bool sure)
{
    char path[192];
    const int n = snprintf(path, sizeof(path), "%s%s/%s", root, folder, name);
    if (n < 0 || (size_t)n >= sizeof(path)) return !sure;
    struct stat st;
    if (stat(path, &st) == 0) return true;
    return !sure && errno != ENOENT && errno != ENOTDIR;
}

const char *agent_home_pending(const char *root)
{
    for (size_t i = 0; i < sizeof(MOVED) / sizeof(MOVED[0]); i++) {
        const bool earlier = look(root, AGENT_HOME_EARLIER, MOVED[i].name, false) ||
                             (MOVED[i].also && look(root, AGENT_HOME_EARLIER, MOVED[i].also, false));
        if (!earlier) continue;
        const bool here = look(root, AGENT_HOME_DIR, MOVED[i].name, true) ||
                          (MOVED[i].also && look(root, AGENT_HOME_DIR, MOVED[i].also, true));
        if (!here) return MOVED[i].name;
    }
    return NULL;
}
