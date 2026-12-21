// bl_hosver — see bl_hosver.h.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_hosver.h"

#define BL_HOSVER_ATMOSPHERE (1u << 31)

uint32_t bl_hosver_choose(uint32_t loader, uint32_t sys)
{
    const uint32_t l = loader & ~BL_HOSVER_ATMOSPHERE;
    const uint32_t s = sys & ~BL_HOSVER_ATMOSPHERE;
    return s > l ? (s | (loader & BL_HOSVER_ATMOSPHERE)) : loader;
}

#ifdef __SWITCH__
#include <switch.h>

int bl_hosver_sync(void)
{
    int raised = 0;
    if (R_FAILED(setsysInitialize())) return 0;
    SetSysFirmwareVersion fw;
    if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
        const u32 cur = hosversionGet();
        const u32 want = bl_hosver_choose(cur, MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        if (want != cur) {
            hosversionSet(want);
            raised = 1;
        }
    }
    setsysExit();
    return raised;
}
#else
int bl_hosver_sync(void) { return 0; }
#endif
