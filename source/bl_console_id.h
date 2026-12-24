// bl_console_id — the id a console goes by on the broker and in Home
// Assistant, made from the NAND instead of drawn at random and kept on the
// SD card. The id used to be 8 random hex digits written once into link.conf:
// a reinstall (a fresh SD card, a wiped config/, a new Atmosphère) lost it and
// the console came back as a second device.
//
// What it is made from: set:sys GetMiiAuthorId, 16 random bytes the console
// made when it was set up and keeps in its system save, so they survive
// anything done to the SD card and are the same on a sysMMC and its
// untouched copy. PRODINFO (the serial number, set:cal) is not used: many
// consoles run with it blanked or backed up, so it is not always there. The
// id is the first 4 bytes of SHA-256("boreale/console-id/1" 0x00 author id),
// as 8 lower-case hex digits: the same shape as before, so topics, client ids
// and discovery do not change; the author id itself is secret (the recovery
// MAC's key, core/rescue.h) and never leaves the console.
//
// The id stored in link.conf is not rewritten: it stays what it was and,
// when it differs from the derived one, it is the `former` id the console
// publishes (system document, `console.former_id`) so that Home Assistant can
// attach the console it knew. Pure C, no libnx (the caller reads the author
// id), host-tested in tests/console_id.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BL_CONSOLE_AUTHOR_SIZE 16   // set:sys GetMiiAuthorId
#define BL_CONSOLE_ID_LEN      8    // BL_LINK_ID_LEN, SYNC_ID_LEN

typedef enum {
    BlConsoleIdSource_None = 0,   // no author id and no stored id: no id yet (the app makes one)
    BlConsoleIdSource_Stored,     // no usable author id: the id stored in link.conf is kept
    BlConsoleIdSource_Nand,       // made from the author id
} BlConsoleIdSource;

typedef struct {
    BlConsoleIdSource source;
    char              id[BL_CONSOLE_ID_LEN + 1];       // the id to use; "" when source is None
    char              former[BL_CONSOLE_ID_LEN + 1];   // the stored id this one replaces; "" when none
} BlConsoleId;

// Whether the 16 bytes can be an author id: not all one byte (zeros, 0xff:
// what a failed or blanked read leaves).
bool bl_console_author_usable(const uint8_t author[BL_CONSOLE_AUTHOR_SIZE]);

// The id of an author id: 8 lower-case hex digits and a NUL. False (and
// `out` empty) when the author id is not usable.
bool bl_console_id_derive(const uint8_t author[BL_CONSOLE_AUTHOR_SIZE], char out[BL_CONSOLE_ID_LEN + 1]);

// The id to use: `stored` is link.conf's console_id ("" or NULL: none),
// `author` the author id read from set:sys (NULL: it could not be read).
// `former` is set only when the id comes from the NAND and replaces a valid
// stored one that differs.
void bl_console_id_resolve(const char *stored, const uint8_t *author, BlConsoleId *out);

// Whether two answers say the same thing (source, id, former id): a reload that
// changes nothing is not worth telling again.
bool bl_console_id_same(const BlConsoleId *a, const BlConsoleId *b);

const char *bl_console_id_source_name(BlConsoleIdSource s);   // "none", "stored", "nand"

#ifdef __cplusplus
}
#endif
