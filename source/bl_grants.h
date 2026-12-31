// bl_grants — who may use the relay (bl:link): the parent's decisions and the
// homebrews waiting for one, the two files of config/boreale/ that the agent
// and the apps with the screen share.
//
//   relay-grants.json     written by the app that asks the parent (PlayGuard
//                         behind its code, else Pulka), read by the agent.
//     {"schema":1,"apps":{"asktime":{"name":"Ask for Time","allowed":true,
//      "publish":true,"orders":true,"programs":["hbl"],"granted_at":1798000000}}}
//   relay-requests.json   written by the agent alone, read by the screen.
//     {"schema":1,"requests":[{"module":"asktime","name":"Ask for Time",
//      "version":"0.5.0","identity":"hbl","program_id":"010000000000100D",
//      "first":1798000000,"last":1798000000}]}
//
// An entry of `apps` without `allowed` is no decision and is skipped. A
// revocation is `allowed: false` and the entry stays: removing it forgets the
// decision, and nothing the app left on the broker is cleared.
//
// An identity says which program asked, as far as the console can tell:
//   "hbl"       a .nro, through the homebrew loader. Every .nro looks alike.
//   16 hex      a title or a sysmodule, by its program id.
//   "unknown"   not said (Hello, or a console that cannot tell).
// It tells programs apart against mistakes and name clashes. It is no proof:
// a homebrew reads and writes the whole SD card, these files included.
//
// Allocation-free: the text is cut into the caller's tokens.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_app.h"
#include "bl_jread.h"
#include "bl_link_conf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BL_GRANTS_FILE     BL_LINK_CONF_DIR "/relay-grants.json"
#define BL_REQUESTS_FILE   BL_LINK_CONF_DIR "/relay-requests.json"
#define BL_GRANTS_SCHEMA   1
#define BL_REQUESTS_SCHEMA 1

#define BL_GRANTS_MAX      16    // apps with a decision: those past it are not read, so not admitted
#define BL_GRANT_PROGRAMS  4     // identities one app is allowed under
#define BL_REQUESTS_MAX    8     // waiting: the one asked longest ago makes room
#define BL_IDENTITY_MAX    17    // 16 hex digits and the NUL
#define BL_IDENTITY_HBL     "hbl"
#define BL_IDENTITY_UNKNOWN "unknown"
#define BL_REQUEST_EXTRA   128   // members of a request this version does not know

// Tokens and text enough for a full file of either kind.
#define BL_GRANTS_TOKENS   640
#define BL_GRANTS_TEXT     8192

typedef enum {
    BlGrantsRead_Ok,
    BlGrantsRead_Newer,   // of a newer schema: taken as absent, never written over
    BlGrantsRead_Bad,     // not such a document (cut, hand-edited)
} BlGrantsRead;

typedef struct {
    char    module[BL_APP_MODULE_MAX];
    bool    allowed, publish, orders;
    uint8_t n_programs;
    char    programs[BL_GRANT_PROGRAMS][BL_IDENTITY_MAX];
} BlGrant;

typedef struct {
    size_t  count;
    BlGrant items[BL_GRANTS_MAX];
} BlGrants;

typedef struct {
    char    module[BL_APP_MODULE_MAX];
    char    name[BL_APP_NAME_MAX];        // what the homebrew calls itself
    char    version[BL_APP_VERSION_MAX];
    char    identity[BL_IDENTITY_MAX];
    char    program_id[BL_IDENTITY_MAX];  // 16 hex, "" not known (the loader's host for "hbl")
    int64_t first, last;                  // epoch seconds, 0 not known
    char    extra[BL_REQUEST_EXTRA];
} BlRequest;

typedef struct {
    size_t    count;
    BlRequest items[BL_REQUESTS_MAX];
} BlRequests;

// 16 upper-case hex digits.
void bl_identity_program(uint64_t program_id, char out[BL_IDENTITY_MAX]);

// `g` is emptied first, and stays empty unless Ok.
BlGrantsRead bl_grants_parse(BlGrants *g, const char *text, size_t len, BlJTok *toks, int n_toks);
const BlGrant *bl_grants_find(const BlGrants *g, const char *module);
bool bl_grant_has_program(const BlGrant *grant, const char *identity);

BlGrantsRead bl_requests_parse(BlRequests *r, const char *text, size_t len, BlJTok *toks, int n_toks);
// The length written, 0 when `cap` is too small.
size_t bl_requests_write(const BlRequests *r, char *out, size_t cap);
// Notes that `ask` (module, name, version, identity, program_id) asked at
// `now`. One entry per module and identity. True when the file is to be
// written: a new entry, another name or version, or an hour since `last`.
bool bl_requests_note(BlRequests *r, const BlRequest *ask, int64_t now);
// Drops the requests the parent has answered: refused, or allowed under that
// identity. True when one went.
bool bl_requests_prune(BlRequests *r, const BlGrants *g);

#ifdef __cplusplus
}
#endif
