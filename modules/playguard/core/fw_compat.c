// fw_compat — the platform and firmware rule behind sysinfo_compat (fw_policy.h).
// Pure: no console, tested on the host (tests/compat).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "fw_policy.h"

SysCompat sys_compat_for(SysPlatform platform, u32 hos_version)
{
    switch (platform) {
    case SysPlatform_Atmosphere:
        if (hos_version < PCTL_FW_MIN_PLAYTIMER) return SysCompat_PlayTimerUnsupported;
        if (hos_version > PCTL_FW_TESTED_MAX)    return SysCompat_UntestedNewer;
        return SysCompat_Ok;
    case SysPlatform_KaiHen:
        // The Switch 1 table does not apply: another firmware line, no
        // Atmosphère, no writes proved. Frozen at PCTL_FW_SWITCH2_*.
        if (hos_version < PCTL_FW_SWITCH2_MIN || hos_version > PCTL_FW_SWITCH2_MAX) return SysCompat_Switch2Outside;
        return SysCompat_Switch2ReadOnly;
    case SysPlatform_Unknown:
    case SysPlatform_Other:
    default:
        return SysCompat_NotAtmosphere;
    }
}
