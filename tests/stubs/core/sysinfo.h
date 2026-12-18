// Stands in for boreale-kit's core/sysinfo.h: the agent's IPC code only names the type, the
// firmware policy (tests/compat) reads these fields and MAKEHOSVERSION.
#pragma once
#include <stdbool.h>
#include "core/nx_types.h"
#define MAKEHOSVERSION(major, minor, micro) (((u32)(major) << 16) | ((u32)(minor) << 8) | (u32)(micro))
typedef struct { u32 hos_version; bool is_atmosphere; bool kaihen_marker; u32 product_model; } SysInfo;
