// sys_compat_for: what the platform and the firmware make of PlayGuard.
// Atmosphère keeps its Switch 1 range; kaiHEN (Switch 2) has its own frozen table, read-only;
// anything else is not supported.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"
#include "fw_policy.h"

#define V(a, b, c) MAKEHOSVERSION(a, b, c)

int main(void)
{
    // Atmosphère: unchanged.
    CHECK(sys_compat_for(SysPlatform_Atmosphere, V(21, 0, 0)) == SysCompat_Ok);
    CHECK(sys_compat_for(SysPlatform_Atmosphere, PCTL_FW_TESTED_MAX) == SysCompat_Ok);
    CHECK(sys_compat_for(SysPlatform_Atmosphere, PCTL_FW_TESTED_MAX + 1) == SysCompat_UntestedNewer);
    CHECK(sys_compat_for(SysPlatform_Atmosphere, V(20, 5, 0)) == SysCompat_PlayTimerUnsupported);
    CHECK(sys_compat_for(SysPlatform_Atmosphere, 0) == SysCompat_PlayTimerUnsupported);

    // kaiHEN: the frozen table, read-only, whatever the Switch 1 range says.
    CHECK(sys_compat_for(SysPlatform_KaiHen, V(23, 0, 0)) == SysCompat_Switch2ReadOnly);
    CHECK(sys_compat_for(SysPlatform_KaiHen, V(23, 0, 1)) == SysCompat_Switch2ReadOnly);
    CHECK(sys_compat_for(SysPlatform_KaiHen, V(23, 0, 2)) == SysCompat_Switch2Outside);
    CHECK(sys_compat_for(SysPlatform_KaiHen, V(23, 6, 0)) == SysCompat_Switch2Outside);
    CHECK(sys_compat_for(SysPlatform_KaiHen, V(22, 9, 9)) == SysCompat_Switch2Outside);
    CHECK(sys_compat_for(SysPlatform_KaiHen, 0) == SysCompat_Switch2Outside);

    // Anything else, or nothing read yet.
    CHECK(sys_compat_for(SysPlatform_Other, V(21, 0, 0)) == SysCompat_NotAtmosphere);
    CHECK(sys_compat_for(SysPlatform_Unknown, V(21, 0, 0)) == SysCompat_NotAtmosphere);
    CHECK(sys_compat_for((SysPlatform)99, V(21, 0, 0)) == SysCompat_NotAtmosphere);

    return CHECK_DONE("compat");
}
