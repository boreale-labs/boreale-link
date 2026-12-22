// bl_redact — what names the console or its network, kept out of a journal.
//
// The agent passes every line through it before the line is kept or written,
// so neither the broker's address nor the console's id reaches the SD card,
// at any level. The marks and the rules are those of boreale-kit's report
// filter (util/privacy.cpp), so that a line reads the same whichever of the
// two cleaned it:
//
//     <broker>     the broker's address, as given to bl_redact_add
//     <id>         a console id: one given, or the 8 hex digits after
//                  "boreale/", "playguard/" or "boreale_" in a topic
//     <lan-ip>     a private IPv4 address; <ip> any other, and IPv6
//     <mac>        a MAC address
//     <lan-host>   a name of the local network (nas.local, broker.lan…)
//
// The kit's other rules (serial number, accounts, tokens, e-mail addresses)
// are for the homebrews' reports: the agent never writes any of those.
//
// The values given are the current ones and the ones before, for the lines
// still to come about a connection being left. No allocation, no lock: the
// caller holds its own around both calls.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_REDACT_WORDS    12
#define BL_REDACT_WORD_MAX 254   // BL_LINK_HOST_MAX

typedef enum {
    BlRedact_Broker = 0,
    BlRedact_Id,
} BlRedactKind;

typedef struct {
    struct {
        char         value[BL_REDACT_WORD_MAX];
        BlRedactKind kind;
    } words[BL_REDACT_WORDS];   // the oldest first
    size_t count;
} BlRedact;   // zeroed: no word

// Hides `value` from now on; "" and NULL are ignored. One given again becomes
// the newest; when the table is full the oldest goes.
void bl_redact_add(BlRedact *r, BlRedactKind kind, const char *value);

// Copies text to out (not the same buffer) with the marks in place, cut to
// fit. A given value that was itself cut in the text is hidden too: its start
// at the end of the text, or its first 40 characters anywhere. Returns the
// length, 0 when cap is 0.
size_t bl_redact(const BlRedact *r, const char *text, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
