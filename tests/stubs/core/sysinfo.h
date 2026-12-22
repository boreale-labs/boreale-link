// Stands in for boreale-kit's core/sysinfo.h: the agent's IPC code only names the type, the
// firmware policy (tests/compat) reads the version, the platform and MAKEHOSVERSION, the system
// document (tests/system) the rest.
#pragma once
#include <stdbool.h>
#include "core/nx_types.h"
#define MAKEHOSVERSION(major, minor, micro) (((u32)(major) << 16) | ((u32)(minor) << 8) | (u32)(micro))
typedef struct {
    u32 hos_version; bool is_atmosphere; bool kaihen_marker; u32 product_model;
    bool ams_valid; u8 ams_major, ams_minor, ams_micro; bool emummc_valid, emummc, blank_valid, blank;
} SysInfo;
typedef enum { SysStorage_Unknown = 0, SysStorage_SysMMC, SysStorage_EmuMMC } SysStorage;
static inline SysStorage sysinfo_storage(const SysInfo *info)
{
    if (!info->is_atmosphere || !info->emummc_valid) return SysStorage_Unknown;
    return info->emummc ? SysStorage_EmuMMC : SysStorage_SysMMC;
}
