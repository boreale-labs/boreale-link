// probe_ldn — the console half of the direct-link trials (T22, T23): a wireless
// network between two consoles (the ldn service, the games' local
// communication), the timed transfers of probe_link.h over it, and the return
// to the Wi-Fi. While the link is up the console is off its own network.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "probe_text.h"

typedef enum {
    ProbeLdnRole_Open = 0,   // T22: opens the network and waits for the other console
    ProbeLdnRole_Join,       // T23: looks for it and joins
} ProbeLdnRole;

typedef struct {
    ProbeLog *log;
    uint64_t (*now_ms)(void);
    bool (*alive)(void);     // false: the person skipped, or the system asked to close
    bool (*closing)(void);   // the system asked to close: the last waits are cut short
} ProbeLdnHost;

// The whole trial: the parental check, the link, both rounds, and in every case
// the link closed and the console given back as it was. `verdict` gets the
// short text of the report.
void probe_ldn_run(ProbeLdnRole role, const ProbeLdnHost *host, char *verdict, size_t cap);
