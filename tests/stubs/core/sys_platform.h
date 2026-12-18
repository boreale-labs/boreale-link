// Stands in for boreale-kit's core/sys_platform.h: the enum the firmware policy switches on
// (tests/compat). Keep the values in step with the kit's header.
#pragma once
typedef enum { SysPlatform_Unknown = 0, SysPlatform_Atmosphere, SysPlatform_KaiHen, SysPlatform_Other } SysPlatform;
