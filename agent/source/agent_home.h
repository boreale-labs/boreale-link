// agent_home — where PlayGuard's files are, sd:/config/boreale/playguard/, and
// whether they are there yet. They were in sd:/config/playguard/ and PlayGuard
// moves them (the agent moves nothing): until it has, the agent reads and writes
// none of them, or a file it wrote in the new folder would keep PlayGuard's own
// from being moved over it.
//
// The check of the earlier folder goes with PlayGuard's takeover of it.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stddef.h>

#define AGENT_HOME_DIR     "config/boreale/playguard"   // under the SD card's root
#define AGENT_HOME_EARLIER "config/playguard"

// NULL when the agent may use AGENT_HOME_DIR; else the first entry PlayGuard
// has still to move, under AGENT_HOME_EARLIER (a constant string). `root` is
// the SD card's, its slash included ("sdmc:/"). An entry is still to move while
// it is in the earlier folder and not in the new one; anything else left in the
// earlier folder (a journal, a file of another program) does not count. A look
// that fails for another reason than a missing file counts as "still there".
const char *agent_home_pending(const char *root);
