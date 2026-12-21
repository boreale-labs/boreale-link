// bl_hosver — the firmware version the service layer gates its commands on.
//
// An NRO started on a Switch 2 is told 20.0.0 by its loader while set:sys says
// 23.0.1, and libnx gates every service command (hosversionAtLeast) on the
// loader's number: PlayGuard and PlayShelf then refuse the play timer. A
// homebrew calls bl_hosver_sync() once at startup, before its first service
// command; the agent does the same in its own __appInit.
//
// Not thread-safe: called once, before any thread starts.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The value to give hosversionSet(): `sys` (MAKEHOSVERSION of set:sys's
// firmware) when it is above `loader`'s number, otherwise `loader` as it is.
// Bit 31 (Atmosphère's mark) is the loader's and always kept. Pure.
uint32_t bl_hosver_choose(uint32_t loader, uint32_t sys);

// Reads set:sys and, when it is above what the loader gave, raises
// hosversionSet() to it. Returns 1 when the number was raised, 0 when it was
// left (already right, or set:sys unreadable). Switch only: elsewhere 0.
int bl_hosver_sync(void);

#ifdef __cplusplus
}
#endif
