// bl_hosver: set:sys wins over a lower loader number; Atmosphère's mark stays.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_hosver.h"
#include "check.h"

#define V(a, b, c) (((uint32_t)(a) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(c))
#define AMS (1u << 31)

int main(void)
{
    CHECK(bl_hosver_choose(V(20, 0, 0), V(23, 0, 1)) == V(23, 0, 1));            // Switch 2: the loader lies
    CHECK(bl_hosver_choose(V(20, 0, 0) | AMS, V(23, 0, 1)) == (V(23, 0, 1) | AMS));
    CHECK(bl_hosver_choose(V(21, 0, 0), V(21, 0, 0)) == V(21, 0, 0));            // equal: unchanged
    CHECK(bl_hosver_choose(V(21, 0, 0) | AMS, V(20, 1, 0)) == (V(21, 0, 0) | AMS));  // never lowered
    CHECK(bl_hosver_choose(V(19, 0, 1), V(19, 0, 2)) == V(19, 0, 2));
    CHECK(bl_hosver_choose(V(20, 0, 0), V(23, 0, 1) | AMS) == V(23, 0, 1));      // sys's own bit 31 is not taken
    CHECK(bl_hosver_sync() == 0);                                                 // host build: nothing to read
    return CHECK_DONE("bl_hosver ok");
}
