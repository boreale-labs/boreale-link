// The change check of boreale-kit's core/write_guard.h, as far as sync_exec
// calls it; the suite that needs it defines the two.
#pragma once
#include <stdbool.h>

#include "nx_types.h"

bool   core_read_only(void);
Result core_change_allowed(void);
