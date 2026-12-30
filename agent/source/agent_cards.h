// agent_cards — the cards on the Switch 2's screen, drawn by sw2-notify-lib
// (agent/NOTIFY_REF) when the agent is built with it (switch2.mk: AGENT_CARDS).
// Without it, and on every other build, these do nothing.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef AGENT_CARDS
// Starts or stops the drawing (agent.conf's notify), from the loop's thread.
void agent_cards_set(bool on);
bool agent_cards_on(void);
void agent_cards_show(const char *title, const char *text, bool warning);
// The library's command from another homebrew, on a session of the plugin:
// while on, the agent draws their cards too. False: not the library's.
bool agent_cards_command(uint32_t command_id, const void *in, size_t in_len, void *out, size_t *out_len);
#else
static inline void agent_cards_set(bool on) { (void)on; }
static inline bool agent_cards_on(void) { return false; }
static inline void agent_cards_show(const char *title, const char *text, bool warning)
{
    (void)title; (void)text; (void)warning;
}
static inline bool agent_cards_command(uint32_t command_id, const void *in, size_t in_len, void *out, size_t *out_len)
{
    (void)command_id; (void)in; (void)in_len; (void)out; (void)out_len;
    return false;
}
#endif
