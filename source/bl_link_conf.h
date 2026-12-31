// bl_link_conf — the broker's settings the Boréale homebrews share,
// sd:/config/boreale/link.conf: where the broker is, how to reach it, who
// the console is on it and under which prefixes. Set once, read by every
// homebrew (and their sysmodules); each keeps its own keys in its own file.
// A bl_kv file with a `schema`: the keys a version does not know are kept
// and written back, a file of a newer schema is read but never written over.
//
// The password may be sealed for this console (`password_box=`, `schema` 2,
// util/secret_box's "v1:…" of boreale-kit): a copy of the card, a zip or a
// report then holds no password. It is not a protection against a homebrew
// written for it: any program of the console can derive the same key.
// A file with a plain password stays `schema` 1 and is read as ever.
//
//     BlLinkConf c;
//     bl_link_conf_defaults(&c);
//     if (read_file(BL_LINK_CONF_FILE, text, &len)) bl_link_conf_parse(&c, text, len);
//     bl_link_conf_unlock(&c, &key);   // `password` from the box, if any
//     …
//     if (bl_link_conf_may_write(&c) && (n = bl_link_conf_write(&c, out, sizeof(out)))) save(out, n);
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bl_kv.h"

#ifdef __cplusplus
extern "C" {
#endif

// The file, under the SD card's root, and its certificate authority's
// usual place beside it.
#define BL_LINK_CONF_DIR    "config/boreale"
#define BL_LINK_CONF_FILE   BL_LINK_CONF_DIR "/link.conf"
#define BL_LINK_CONF_CA     BL_LINK_CONF_DIR "/ca.pem"

// 2: the password is sealed. A file is written with 1 unless it holds a box.
#define BL_LINK_CONF_SCHEMA 2

#define BL_LINK_HOST_MAX    254
#define BL_LINK_USER_MAX    65
#define BL_LINK_PASS_MAX    129
#define BL_LINK_BOX_MAX     256    // the sealed password: "v1:" and the base64
#define BL_LINK_PATH_MAX    128
#define BL_LINK_ID_LEN      8      // the console id: 8 lower-case hex digits
#define BL_LINK_NAME_MAX    33
#define BL_LINK_PREFIX_MAX  33
#define BL_LINK_KEPT_MAX    1024   // the lines of keys this version does not know

// The MQTT version spoken to the broker.
typedef enum {
    BlLinkMqtt_Auto = 0,   // 5.0, else 3.1.1 when the broker refuses 5.0
    BlLinkMqtt_V5   = 1,
    BlLinkMqtt_V311 = 2,
} BlLinkMqtt;

typedef struct {
    bool       enabled;                         // the link is on
    char       host[BL_LINK_HOST_MAX];
    uint16_t   port;                            // 1883; 8883 is TLS's
    bool       tls;
    char       ca_file[BL_LINK_PATH_MAX];       // PEM, for a broker with a private certificate authority
    BlLinkMqtt mqtt_version;
    char       username[BL_LINK_USER_MAX];
    char       password[BL_LINK_PASS_MAX];      // "" with a box not unlocked
    char       password_box[BL_LINK_BOX_MAX];   // the sealed password, "" none
    char       opened[BL_LINK_PASS_MAX];        // what the box holds, once unlocked
    bool       allow_anonymous;                 // connect without a user name
    char       clear_broker[BL_LINK_HOST_MAX + 8];    // "host:port" accepted without TLS, "" none
    char       console_id[BL_LINK_ID_LEN + 1];  // random, made once; "" not yet
    char       console_name[BL_LINK_NAME_MAX];  // "" the console's own
    char       topic_prefix[BL_LINK_PREFIX_MAX];      // "boreale"
    char       discovery_prefix[BL_LINK_PREFIX_MAX];  // "homeassistant"
    bool       read;                            // the file had at least one line read
    BlKvFile   file;                            // its schema, what it skipped, the lines kept
    char       kept[BL_LINK_KEPT_MAX];
} BlLinkConf;

void bl_link_conf_defaults(BlLinkConf *c);
// A BlLinkConf may be copied by value.
// Reads `text` over the defaults (call bl_link_conf_defaults first): a value
// out of range keeps its default, an unknown key is kept for the round trip.
void bl_link_conf_parse(BlLinkConf *c, const char *text, size_t len);
// Whether what was read may be written back (bl_kv_may_rewrite): not a file
// of a newer schema, nor one with a line skipped or kept lines lost.
bool bl_link_conf_may_write(const BlLinkConf *c);
// The file's content, the keys kept after its own; the length written, 0
// when `cap` is too small.
size_t bl_link_conf_write(const BlLinkConf *c, char *out, size_t cap);

// What a program seals and opens the password with: the console's key. The
// apps give boreale-kit's secret_box::seal_shared / open_shared, the agent
// sealed_box_open with device_key_of(BOREALE_KEY). NULL for what it cannot do.
typedef struct {
    bool (*seal)(void *ctx, const char *clear, char *box, size_t cap);
    bool (*open)(void *ctx, const char *box, char *clear, size_t cap);
    void *ctx;
} BlLinkKey;

typedef enum {
    BlLinkPassword_None = 0,   // no password
    BlLinkPassword_Clear,      // plain in the file (or typed, not yet written)
    BlLinkPassword_Sealed,     // unlocked from its box
    BlLinkPassword_Locked,     // a box this program cannot open: another console's card,
                               // a damaged one, no key. The person types it again
} BlLinkPassword;

BlLinkPassword bl_link_conf_password(const BlLinkConf *c);
// Opens the box into `password`; the state afterwards.
BlLinkPassword bl_link_conf_unlock(BlLinkConf *c, const BlLinkKey *key);
// The person's new password, "" none: the box goes. False when too long.
bool bl_link_conf_set_password(BlLinkConf *c, const char *password);
// Seals a plain password, the box opened again and compared before it is
// taken: true when the file, written now, holds no plain password. False,
// nothing changed, without a password or a key, or for a file not to be
// written over.
//
// A program that does not know `password_box` reads no password at all, so
// only an app seals, and only when (none of this is checked here):
//   - the console is not a Switch 2 (the key was never tried there);
//   - every homebrew of apps/ whose .nro is there says bl_app.reads_sealed;
//   - no agent is installed, or the running one answers AgentCmd_SealedLink.
// The agent never writes link.conf.
bool bl_link_conf_seal(BlLinkConf *c, const BlLinkKey *key);

// A broker without TLS. The person is warned and accepts it for one address,
// host and port: kept as `clear_broker=`, so another address asks again, and
// gone once TLS is on. A broker already set without TLS keeps working: this is
// what tells a screen whether the warning was answered, it blocks nothing.
bool bl_link_conf_clear_accepted(const BlLinkConf *c);
// The person accepted the broker as set now; false with TLS on or no host.
bool bl_link_conf_accept_clear(BlLinkConf *c);
// The acceptance withdrawn.
void bl_link_conf_forget_clear(BlLinkConf *c);

// 8 lower-case hex digits.
bool bl_link_id_valid(const char *id);
// A topic level we put our own names under: letters, digits, '_' and '-'.
bool bl_link_prefix_valid(const char *s);
// "auto" / "5" / "3.1.1", as the file writes it.
const char *bl_link_mqtt_name(BlLinkMqtt v);

#ifdef __cplusplus
}
#endif
