// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_cards.h"

#include <notify.h>

#include "bl_trace.h"

#define CARD_MS 6000

static bool s_on;

static void trace(const char *message) { BL_TRACE(BL_LOG_WARN, "cards", "%s", message); }

void agent_cards_set(bool on)
{
    if (on == s_on) return;
    if (on) {
        notifySetLogger(trace, false);
        s_on = notifyInitialize();
        BL_TRACE(s_on ? BL_LOG_INFO : BL_LOG_WARN, "cards", s_on ? "cards on the screen: on" : "the cards' thread did not start");
    } else {
        s_on = false;
        notifyExit();
        BL_TRACE(BL_LOG_INFO, "cards", "cards on the screen: off");
    }
}

bool agent_cards_on(void) { return s_on; }

void agent_cards_show(const char *title, const char *text, bool warning)
{
    if (!s_on) return;
    const Notification n = { .title = title, .text = text, .duration_ms = CARD_MS,
                             .type = warning ? NotifyType_Warning : NotifyType_Info };
    const NotifyId id = notifyShow(&n);
    BL_TRACE(id ? BL_LOG_DEBUG : BL_LOG_WARN, "cards", "%s: %s", id ? "card shown" : "card refused", text);
}

bool agent_cards_command(uint32_t command_id, const void *in, size_t in_len, void *out, size_t *out_len)
{
    return notifyHandleCommand(command_id, in, in_len, out, out_len);
}
