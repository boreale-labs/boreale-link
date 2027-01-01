// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "agent_outbox.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "agent_core.h"
#include "bl_jread.h"
#include "bl_net.h"
#include "bl_tls.h"
#include "lantern_pin.h"
#include "outbox.h"

#define ACCESS_FILE    "config/boreale/lantern.json"
#define ACCESS_SCHEMA  1
#define ACCESS_MAX     32768   // lantern.json's text, and a server's answer
#define ACCESS_TOKENS  512
#define TOKEN_MAX      513
#define BOX_MAX        2048    // a sealed box of the token or the key
#define PATH_MAX_      192

#define TIMEOUT_MS     30000
#define TOTAL_MS       (15 * 60 * 1000)   // 64 MiB on a slow network
#define SHAKE_TOTAL_MS 45000
#define READ_SLICE_MS  500
#define GIVE_UP_AFTER  (7 * 24 * 3600)    // whatever `expires` says

// Everything a round needs: on the heap while bytes wait, so that an agent
// with none keeps its memory.
typedef struct {
    Outbox       box;
    char         json[OUTBOX_TEXT_MAX];
    size_t       json_len;
    char         text[ACCESS_MAX];
    BlJTok       toks[ACCESS_TOKENS];
    char         token[TOKEN_MAX];
    char         seed[65];
    bool         has_key, pinned;      // pinned: the server is its key, `pin`, and nothing else
    uint8_t      pin[LANTERN_PIN_SIZE];
    LanternPinTls pin_tls;
    uint32_t     changed;              // the addresses that showed another key
    char         token_box[BOX_MAX], key_box[BOX_MAX];
    uint8_t      room[SEALED_BOX_ROOM(BOX_MAX)];
    LanternKey   key;
    char         buf[LANTERN_BUF_SIZE];
    char         scratch[LANTERN_SCRATCH_SIZE];
    char         base[96];
    BlTls        tls;
    BlTcp        tcp;
    // The sending under way.
    const AgentOutboxEnv *env;
    BlIo         inner;
    bool         clear;     // the stream under way has no TLS
    bool         stopped;   // the app took the box, a game started or the agent is leaving
} Work;

static void wipe(void *p, size_t len)
{
    volatile char *v = (volatile char *)p;
    while (len--) *v++ = 0;
}

int64_t agent_outbox_delay(uint32_t tries)
{
    return tries == 0 ? 0 : tries == 1 ? 60 : tries == 2 ? 300 : tries == 3 ? 1800 : 3600;
}

// ---- files ----

static bool path_of(const AgentOutboxEnv *env, const char *homebrew, const char *file, const char *suffix, char *out, size_t cap)
{
    char rel[PATH_MAX_];
    if (!outbox_path(homebrew, file, rel, sizeof(rel))) return false;
    const int n = snprintf(out, cap, "%s%s%s", env->root, rel, suffix);
    return n > 0 && (size_t)n < cap;
}

// The whole file, '\0' ended: its length, -1 when it cannot be read or is longer.
static long read_all(const char *path, char *out, size_t cap)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    const size_t n = fread(out, 1, cap, f);
    const bool bad = ferror(f) != 0;
    fclose(f);
    if (bad || n >= cap) return -1;
    out[n] = '\0';
    return (long)n;
}

static bool there(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

// send.json again, through send.json.tmp.
static bool save(const AgentOutboxEnv *env, Work *w)
{
    char path[PATH_MAX_], tmp[PATH_MAX_];
    static char out[OUTBOX_TEXT_MAX];   // the checks thread alone
    const size_t n = outbox_write(&w->box, w->json, w->json_len, out, sizeof(out));
    if (!n || !path_of(env, w->box.homebrew, OUTBOX_JSON, "", path, sizeof(path)) ||
        !path_of(env, w->box.homebrew, OUTBOX_JSON, ".tmp", tmp, sizeof(tmp)))
        return false;
    // Its own mode: fopen would ask for 0666.
    const int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "wb");
    if (!f) {
        if (fd >= 0) close(fd);
        return false;
    }
    bool ok = fwrite(out, 1, n, f) == n;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path);   // the console's card does not rename over a file
        ok = rename(tmp, path) == 0;
    }
    if (!ok) ALOG(BL_LOG_WARN, "outbox", "%.64s: send.json not written", w->box.homebrew);
    return ok;
}

static void erase(const AgentOutboxEnv *env, const char *homebrew, const char *file)
{
    char path[PATH_MAX_];
    if (path_of(env, homebrew, file, "", path, sizeof(path)) && there(path) && remove(path) != 0)
        ALOG(BL_LOG_WARN, "outbox", "%.64s: %s not erased", homebrew, file);
}

static const char *const REASONS[] = { "", "expired", "terms", "signed out", "closed to new ones", "too large", "account full",
                                       "another server", "pinned certificate", "refused" };

// Sent, or given up: said in send.json for the app, and the bytes erased.
static void finish(const AgentOutboxEnv *env, Work *w, OutboxState state, OutboxReason reason, int64_t now)
{
    w->box.state = state;
    w->box.reason = reason;
    w->box.done = now;
    save(env, w);
    erase(env, w->box.homebrew, OUTBOX_PAYLOAD);
    if (state == OUTBOX_SENT) ALOG(BL_LOG_INFO, "outbox", "%.64s: backup sent (%llu B, try %u)", w->box.homebrew,
                                   (unsigned long long)w->box.size, (unsigned)w->box.tries);
    else ALOG(BL_LOG_WARN, "outbox", "%.64s: backup given up: %s (%u tries)", w->box.homebrew, REASONS[reason], (unsigned)w->box.tries);
}

// ---- the access (lantern.json) ----

// The value of the member `key` of the object at token `obj`, -1 when none.
static int member(const Work *w, int count, int obj, const char *key)
{
    if (obj < 0 || w->toks[obj].type != BlJ_Obj) return -1;
    for (int i = obj + 1, k = 0; k < w->toks[obj].size; k++) {
        if (bl_jread_eq(w->text, &w->toks[i], key)) return i + 1;
        i = bl_jread_skip(w->toks, count, i + 1);
    }
    return -1;
}

static bool string_of(const Work *w, int count, int obj, const char *key, char *out, size_t cap)
{
    const int i = member(w, count, obj, key);
    out[0] = '\0';
    if (i < 0 || (size_t)(w->toks[i].end - w->toks[i].start) >= cap) return false;
    return bl_jread_str(w->text, &w->toks[i], out, cap);
}

typedef enum {
    ACCESS_OK,
    ACCESS_GONE,      // signed out, or the server removed: the box goes
    ACCESS_UNREADABLE // a newer file, a card or a key that failed: try later
} Access;

static bool open_box(const AgentOutboxEnv *env, Work *w, const uint8_t key[16], const char *box, char *out, size_t cap)
{
    const long n = sealed_box_open(env->crypto, SEALED_SHARED_ID, key, box, strlen(box), w->room, sizeof(w->room));
    const bool ok = n > 0 && (size_t)n < cap;
    if (ok) memcpy(out, w->room, (size_t)n + 1);
    wipe(w->room, sizeof(w->room));
    return ok;
}

static Access access_read(const AgentOutboxEnv *env, Work *w)
{
    char path[PATH_MAX_], tmp[PATH_MAX_ + 4];
    snprintf(path, sizeof(path), "%s%s", env->root, ACCESS_FILE);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    const long n = read_all(path, w->text, sizeof(w->text));
    // Absent, and no write under way: no server is known any more.
    if (n < 0) return !there(path) && !there(tmp) ? ACCESS_GONE : ACCESS_UNREADABLE;
    const int count = bl_jread_parse(w->text, (size_t)n, w->toks, ACCESS_TOKENS);
    if (count < 1 || w->toks[0].type != BlJ_Obj) return ACCESS_UNREADABLE;
    int64_t schema = ACCESS_SCHEMA;
    const int s = member(w, count, 0, "schema");
    if (s >= 0 && (!bl_jread_int(w->text, &w->toks[s], &schema) || schema > ACCESS_SCHEMA)) return ACCESS_UNREADABLE;
    const int entry = member(w, count, member(w, count, 0, "servers"), w->box.uid);
    if (entry < 0 || !string_of(w, count, entry, "token", w->token_box, sizeof(w->token_box))) return ACCESS_GONE;
    w->has_key = member(w, count, entry, "key") >= 0;
    if (w->has_key && !string_of(w, count, entry, "key", w->key_box, sizeof(w->key_box))) return ACCESS_UNREADABLE;
    w->pinned = member(w, count, entry, "spki") >= 0;
    if (w->pinned) {
        // A pin that cannot be read is not an absent one: nothing is sent.
        char hex[2 * LANTERN_PIN_SIZE + 1];
        if (!string_of(w, count, entry, "spki", hex, sizeof(hex)) || !lantern_pin_of_hex(w->pin, hex)) return ACCESS_UNREADABLE;
    }

    uint8_t console[16];
    if (!env->console_key(console)) return ACCESS_UNREADABLE;
    // A box this console cannot open is no access: the apps pair again.
    Access a = ACCESS_OK;
    if (!open_box(env, w, console, w->token_box, w->token, sizeof(w->token))) a = ACCESS_GONE;
    else if (w->has_key && !open_box(env, w, console, w->key_box, w->seed, sizeof(w->seed))) a = ACCESS_GONE;
    wipe(console, sizeof(console));
    return a;
}

// ---- the stream: it dies as soon as the sending has to stop ----

static bool must_stop(Work *w)
{
    if (!w->stopped && (!w->env->ready(w->env->ctx) || w->env->held(w->env->ctx, w->box.homebrew))) w->stopped = true;
    return w->stopped;
}

static int io_open(void *ctx, const char *host, uint16_t port, int timeout_ms, char *err, size_t err_size)
{
    Work *w = ctx;
    if (must_stop(w)) return -1;
    const int rc = w->inner.open(w->inner.ctx, host, port, timeout_ms, err, err_size);
    // Plain HTTP goes to the local network only, judged on the address reached
    // (SPEC.md § 2.6): nothing is written to another one.
    if (rc == 0 && w->clear && bl_net_io_local(&w->inner) == 0) {
        w->inner.close(w->inner.ctx);
        snprintf(err, err_size, "plain HTTP goes to the local network only");
        return -1;
    }
    return rc;
}

static int io_write(void *ctx, const void *buf, size_t len, int timeout_ms)
{
    Work *w = ctx;
    return must_stop(w) ? -1 : w->inner.write(w->inner.ctx, buf, len, timeout_ms);
}

// In short waits: an answer can take long (64 MiB to hash), and the app or a
// game must not wait for it.
static long io_read(void *ctx, void *buf, size_t len, int timeout_ms)
{
    Work *w = ctx;
    for (int left = timeout_ms; !must_stop(w); left -= READ_SLICE_MS) {
        const int wait = left < READ_SLICE_MS ? left : READ_SLICE_MS;
        const long r = w->inner.read(w->inner.ctx, buf, len, wait);
        if (r != 0 || left <= READ_SLICE_MS) return r;
    }
    return -1;
}

static void io_close(void *ctx)
{
    Work *w = ctx;
    w->inner.close(w->inner.ctx);
}

typedef struct {
    Work *w;
    bool  tls;
} Stream;

static BlIo stream_open(void *ctx)
{
    Stream *s = ctx;
    Work *w = s->w;
    w->clear = !s->tls;
    // A pinned server's key is checked here, over plain TCP: the console's own
    // check knows authorities only.
    const bool pinned = w->pinned && s->tls;
    if (w->env->io) w->inner = w->env->io(w->env->ctx, s->tls && !pinned);
    else if (s->tls && !pinned) w->inner = bl_tls_io(&w->tls, NULL);
    else {
        memset(&w->tcp, 0, sizeof(w->tcp));
        w->tcp.fd = -1;
        w->inner = bl_tcp_io(&w->tcp);
    }
    if (pinned) w->inner = lantern_pin_io(&w->pin_tls, w->inner, w->pin);
    BlIo io = { w, io_open, io_write, io_read, io_close };
    return io;
}

// ---- the server ----

typedef enum {
    TRY_SENT,
    TRY_LATER,     // no answer, or a passing one: counted, again after a wait
    TRY_STOPPED,   // not counted
    TRY_GIVE_UP,   // `reason` says why
    TRY_ELSEWHERE, // nothing of this server at this address: the other one
} Try;

typedef struct {
    const BlUrl *url;
    int64_t      skew;   // the server's clock minus the console's
} Server;

static bool request(const AgentOutboxEnv *env, Work *w, const Server *server, const char *path, bool signed_in,
                    FILE *body, const uint8_t *sha256, const char *headers, BlHttpResult *out)
{
    Stream stream = { w, server->url->tls };
    LanternRequest rq = {
        .open_io = stream_open, .io_ctx = &stream, .url = server->url, .path = path,
        .token = signed_in ? w->token : NULL, .key = signed_in && w->has_key ? &w->key : NULL,
        .created = env->now(env->ctx) + server->skew, .headers = headers,
        .read_body = body ? lantern_read_file : NULL, .body_ctx = body,
        .body_size = body ? w->box.size : 0, .body_sha256 = body ? sha256 : NULL,
        .timeout_ms = TIMEOUT_MS, .total_ms = body ? TOTAL_MS : SHAKE_TOTAL_MS,
        .buf = w->buf, .buf_size = sizeof(w->buf), .scratch = w->scratch, .scratch_size = sizeof(w->scratch),
        .answer = w->text, .answer_size = sizeof(w->text),
    };
    env->random(rq.nonce, sizeof(rq.nonce));
    const bool answered = lantern_request(&rq, out);
    ALOG(BL_LOG_DEBUG, "outbox", "%.64s: %s, status %d%s%.60s", w->box.homebrew, body ? "upload" : signed_in ? "handshake" : "first look",
         (int)out->status, out->error[0] ? ", " : "", out->error);
    return answered;
}

// The `code` of an error answer (SPEC.md § 12), "" when there is none.
static void code_of(Work *w, char *code, size_t cap)
{
    const int count = bl_jread_parse(w->text, strlen(w->text), w->toks, ACCESS_TOKENS);
    code[0] = '\0';
    if (count > 0) string_of(w, count, 0, "code", code, cap);
}

// What an error status means for this backup.
static Try refusal(Work *w, const BlHttpResult *r, OutboxReason *reason)
{
    char code[32];
    code_of(w, code, sizeof(code));
    ALOG(BL_LOG_DEBUG, "outbox", "%.64s: refused with %d %s", w->box.homebrew, (int)r->status, code);
    switch (r->status) {
    case 401:
        // The clock, or a nonce seen: the next try may pass.
        if (!strcmp(code, "signature_expired") || !strcmp(code, "signature_replayed")) return TRY_LATER;
        *reason = OUTBOX_SIGNED_OUT;
        return TRY_GIVE_UP;
    case 403:
        *reason = !strcmp(code, "agreement_required") ? OUTBOX_TERMS : !strcmp(code, "account_frozen") ? OUTBOX_REFUSED : OUTBOX_CLOSED;
        return TRY_GIVE_UP;
    case 404: *reason = OUTBOX_CLOSED; return TRY_GIVE_UP;
    case 400:
    case 422: *reason = OUTBOX_REFUSED; return TRY_GIVE_UP;
    default: return TRY_LATER;   // 408, 429, 5xx, and what a proxy says
    }
}

// The handshake's uid and base: true when `server` is the one the box names.
static bool same_server(Work *w, int count)
{
    char uid[OUTBOX_UID_MAX];
    return string_of(w, count, 0, "uid", uid, sizeof(uid)) && !strcmp(uid, w->box.uid) &&
           string_of(w, count, 0, "base", w->base, sizeof(w->base)) && w->base[0] == '/' &&
           !strpbrk(w->base, "?# \r\n") && w->base[strlen(w->base) - 1] != '/';
}

static int64_t number_in(const Work *w, int count, int obj, const char *key)
{
    const int i = member(w, count, obj, key);
    int64_t v = 0;
    return i >= 0 && bl_jread_int(w->text, &w->toks[i], &v) ? v : 0;
}

static bool scope(const Work *w, int count, int account, const char *name)
{
    const int list = member(w, count, account, "scopes");
    if (list < 0 || w->toks[list].type != BlJ_Arr) return false;
    for (int i = list + 1, k = 0; k < w->toks[list].size; k++) {
        if (bl_jread_eq(w->text, &w->toks[i], name)) return true;
        i = bl_jread_skip(w->toks, count, i);
    }
    return false;
}

// One address: looked at without the token, then with it, then the upload.
static Try one_address(const AgentOutboxEnv *env, Work *w, const BlUrl *url, FILE *body, const uint8_t *sha256,
                       bool *other, OutboxReason *reason)
{
    Server server = { url, 0 };
    char headers[256];
    snprintf(headers, sizeof(headers), "Lantern-Platform: %s\r\n", w->box.platform);
    BlHttpResult r;

    // Nothing secret goes to an address before it has said it is the server: a
    // local address is another device's on another network.
    if (!request(env, w, &server, "/.well-known/lantern", false, NULL, NULL, headers, &r) || r.status != 200)
        return w->stopped ? TRY_STOPPED : TRY_ELSEWHERE;
    int count = bl_jread_parse(w->text, strlen(w->text), w->toks, ACCESS_TOKENS);
    char uid[OUTBOX_UID_MAX];
    if (count < 1 || !string_of(w, count, 0, "uid", uid, sizeof(uid))) return TRY_ELSEWHERE;
    if (!same_server(w, count)) {
        *other = true;
        return TRY_ELSEWHERE;
    }

    for (int attempt = 0; attempt < 2; attempt++) {
        if (!request(env, w, &server, "/.well-known/lantern", true, NULL, NULL, headers, &r))
            return w->stopped ? TRY_STOPPED : TRY_LATER;
        // A console's clock is often wrong: the server's own, once (L-5.4-8).
        const int64_t date = r.status == 401 ? bl_http_date(r.date) : -1;
        if (date < 0 || attempt) break;
        server.skew = date - env->now(env->ctx);
    }
    if (r.status != 200) return refusal(w, &r, reason);
    count = bl_jread_parse(w->text, strlen(w->text), w->toks, ACCESS_TOKENS);
    if (count < 1 || !same_server(w, count)) return TRY_LATER;
    const int account = member(w, count, 0, "account"), limits = member(w, count, 0, "limits");
    char state[16];
    string_of(w, count, account, "state", state, sizeof(state));
    if (!strcmp(state, "anonymous")) {
        *reason = OUTBOX_SIGNED_OUT;
        return TRY_GIVE_UP;
    }
    if (strcmp(state, "active")) {   // frozen, or a state of a later version
        *reason = OUTBOX_REFUSED;
        return TRY_GIVE_UP;
    }
    int accepts = member(w, count, limits, "app_backups_new");
    bool new_ones = true;
    if (accepts >= 0) bl_jread_bool(w->text, &w->toks[accepts], &new_ones);
    if (number_in(w, count, member(w, count, 0, "features"), "app_backups") < 1 || !scope(w, count, account, "app_backups") ||
        !new_ones) {
        *reason = OUTBOX_CLOSED;
        return TRY_GIVE_UP;
    }
    const int64_t largest = number_in(w, count, limits, "app_backup_size");
    if (largest > 0 && w->box.size > (uint64_t)largest) {
        *reason = OUTBOX_TOO_LARGE;
        return TRY_GIVE_UP;
    }

    char path[256];
    const int p = snprintf(path, sizeof(path), "%s/v1/app-backups/%s", w->base, w->box.homebrew);
    if (p < 0 || (size_t)p >= sizeof(path)) return TRY_LATER;
    snprintf(headers, sizeof(headers),
             "Lantern-Platform: %s\r\nContent-Type: application/octet-stream\r\n"
             "Lantern-Save-Encryption: lantern-app-e2e-1; key_id=%s\r\n",
             w->box.platform, w->box.key_id);
    rewind(body);
    if (!request(env, w, &server, path, true, body, sha256, headers, &r)) return w->stopped ? TRY_STOPPED : TRY_LATER;
    if (r.status == 200 || r.status == 201) return TRY_SENT;
    if (r.status == 413) {   // the size was admitted above: it is the account that is full
        *reason = largest > 0 ? OUTBOX_FULL : OUTBOX_TOO_LARGE;
        return TRY_GIVE_UP;
    }
    return refusal(w, &r, reason);
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c - 'a' + 10; }

// Whether an address of the box may be used. An "https://" one always. An
// "http://" one only when the app recorded the person's acceptance of it in
// send.json (`clear_ok`, a list of "host:port"), and with a device key: a bare
// token never goes in clear (SPEC.md § 2.6).
static bool may_use(Work *w, const BlUrl *url)
{
    if (url->tls) return true;
    // A pinned server is talked to with its key only (L-5.3-4).
    if (w->pinned || !w->has_key) return false;
    char want[160], one[160];
    snprintf(want, sizeof(want), strchr(url->host, ':') ? "[%s]:%u" : "%s:%u", url->host, (unsigned)url->port);
    const int count = bl_jread_parse(w->json, w->json_len, w->toks, ACCESS_TOKENS);
    if (count < 1 || w->toks[0].type != BlJ_Obj) return false;
    for (int i = 1, k = 0; k < w->toks[0].size; k++) {
        const int value = i + 1;
        if (bl_jread_eq(w->json, &w->toks[i], "clear_ok") && w->toks[value].type == BlJ_Arr) {
            for (int j = value + 1, n = 0; n < w->toks[value].size; n++) {
                if ((size_t)(w->toks[j].end - w->toks[j].start) < sizeof(one) && bl_jread_str(w->json, &w->toks[j], one, sizeof(one)) &&
                    !strcasecmp(one, want))
                    return true;
                j = bl_jread_skip(w->toks, count, j);
            }
        }
        i = bl_jread_skip(w->toks, count, value);
    }
    return false;
}

static Try send_box(const AgentOutboxEnv *env, Work *w, FILE *body, OutboxReason *reason)
{
    uint8_t sha256[32];
    for (int i = 0; i < 32; i++) sha256[i] = (uint8_t)(hex(w->box.sha256[2 * i]) << 4 | hex(w->box.sha256[2 * i + 1]));
    if (w->has_key && !lantern_key_of_seed(&w->key, w->seed, env->sha256)) {
        *reason = OUTBOX_SIGNED_OUT;
        return TRY_GIVE_UP;
    }
    wipe(w->seed, sizeof(w->seed));
    const char *urls[2] = { w->box.lan_url, w->box.wan_url };
    bool other = false, usable = false;
    uint32_t addresses = 0;
    w->changed = 0;
    Try t = TRY_LATER;
    for (int i = 0; i < 2; i++) {
        BlUrl url;
        if (!*urls[i] || !bl_url_split(urls[i], &url)) continue;
        if (env->hide) env->hide(env->ctx, url.host);
        addresses++;
        if (!may_use(w, &url)) {
            ALOG(BL_LOG_WARN, "outbox", "%.64s: an address in plain HTTP not used (%s)", w->box.homebrew,
                 w->pinned ? "the server's key is pinned" : "not accepted, or no device key");
            continue;
        }
        usable = true;
        w->pin_tls.changed = false;
        t = one_address(env, w, &url, body, sha256, &other, reason);
        if (w->pin_tls.changed) {
            w->changed++;
            ALOG(BL_LOG_WARN, "outbox", "%.64s: an address shows another key than the pinned one: nothing sent to it", w->box.homebrew);
        }
        if (t != TRY_ELSEWHERE) return t;
    }
    if (!usable) {
        *reason = w->pinned ? OUTBOX_PINNED : OUTBOX_REFUSED;
        return TRY_GIVE_UP;
    }
    // Every address it has shows another key: the server changed it, and only a
    // person can trust the new one, by pairing again. With a second address
    // that said nothing, it may be another device answering on this network.
    if (w->changed && w->changed == addresses) {
        *reason = OUTBOX_PINNED;
        return TRY_GIVE_UP;
    }
    // Another server at the only address that answered: not this one's backup.
    // With a second address that said nothing, it may only be away from home.
    if (other && !(w->box.lan_url[0] && w->box.wan_url[0])) {
        *reason = OUTBOX_OTHER_SERVER;
        return TRY_GIVE_UP;
    }
    return TRY_LATER;
}

// ---- a box ----

// One homebrew's box, its app not holding it. True when it is due.
static bool one_box(const AgentOutboxEnv *env, Work *w, const char *homebrew)
{
    char json[PATH_MAX_], payload[PATH_MAX_];
    if (!path_of(env, homebrew, OUTBOX_JSON, "", json, sizeof(json)) ||
        !path_of(env, homebrew, OUTBOX_PAYLOAD, "", payload, sizeof(payload)))
        return false;
    const long n = read_all(json, w->json, sizeof(w->json));
    if (n < 0) return false;   // none, or being written
    w->json_len = (size_t)n;
    if (outbox_parse(&w->box, w->json, w->json_len) != OUTBOX_READ || strcmp(w->box.homebrew, homebrew)) return false;
    if (w->box.state != OUTBOX_PENDING) {
        erase(env, homebrew, OUTBOX_PAYLOAD);   // cut between the result and the bytes
        return false;
    }
    const int64_t now = env->now(env->ctx);
    if (!now) return false;
    if (now >= w->box.expires || now >= w->box.created + GIVE_UP_AFTER) {
        finish(env, w, OUTBOX_FAILED, OUTBOX_EXPIRED, now);
        return false;
    }
    // A last try in the future is a clock set back: due at once.
    if (w->box.tried && w->box.tried <= now && now < w->box.tried + agent_outbox_delay(w->box.tries)) return false;

    switch (access_read(env, w)) {
    case ACCESS_GONE:
        ALOG(BL_LOG_INFO, "outbox", "%.64s: no access to the server any more: the waiting backup is erased", homebrew);
        erase(env, homebrew, OUTBOX_PAYLOAD);
        erase(env, homebrew, OUTBOX_JSON);
        return false;
    case ACCESS_UNREADABLE:
        ALOG(BL_LOG_DEBUG, "outbox", "%.64s: the access cannot be read for now", homebrew);
        return false;
    case ACCESS_OK: break;
    }
    if (w->pinned) ALOG(BL_LOG_DEBUG, "outbox", "%.64s: a server with a pinned key", homebrew);
    if (!env->ready(env->ctx)) return true;

    struct stat st;
    FILE *body = stat(payload, &st) == 0 && (uint64_t)st.st_size == w->box.size ? fopen(payload, "rb") : NULL;
    if (!body) {
        finish(env, w, OUTBOX_FAILED, OUTBOX_REFUSED, now);   // the bytes are not those it names
        return false;
    }
    // Counted before it is made: an agent that dies in the middle does not
    // start over at once for ever.
    const uint32_t tries = w->box.tries;
    const int64_t tried = w->box.tried;
    w->box.tries++;
    w->box.tried = now;
    if (!save(env, w)) {
        fclose(body);
        return false;
    }
    ALOG(BL_LOG_INFO, "outbox", "%.64s: sending the waiting backup (%llu B, try %u)", homebrew, (unsigned long long)w->box.size,
         (unsigned)w->box.tries);
    w->env = env;
    w->stopped = false;
    OutboxReason reason = OUTBOX_REFUSED;
    const Try t = send_box(env, w, body, &reason);
    fclose(body);
    lantern_key_wipe(&w->key);
    wipe(w->token, sizeof(w->token));
    wipe(w->seed, sizeof(w->seed));
    const int64_t done = env->now(env->ctx);
    switch (t) {
    case TRY_SENT: finish(env, w, OUTBOX_SENT, OUTBOX_NO_REASON, done); return false;
    case TRY_GIVE_UP: finish(env, w, OUTBOX_FAILED, reason, done); return false;
    case TRY_STOPPED:
        w->box.tries = tries;
        w->box.tried = tried;
        save(env, w);
        ALOG(BL_LOG_INFO, "outbox", "%.64s: sending stopped, the backup waits", homebrew);
        return true;
    default:
        ALOG(BL_LOG_INFO, "outbox", "%.64s: not sent, again in %lld s", homebrew, (long long)agent_outbox_delay(w->box.tries));
        return false;
    }
}

bool agent_outbox_step(const AgentOutboxEnv *env)
{
    char dir[PATH_MAX_];
    snprintf(dir, sizeof(dir), "%s%s", env->root, OUTBOX_DIR);
    DIR *d = opendir(dir);
    if (!d) return false;
    bool due = false;
    Work *w = NULL;
    for (const struct dirent *e; (e = readdir(d));) {
        char payload[PATH_MAX_];
        // Without bytes there is nothing to send: a sent box keeps only its
        // send.json, for its app.
        if (!outbox_homebrew_valid(e->d_name) ||
            !path_of(env, e->d_name, OUTBOX_PAYLOAD, "", payload, sizeof(payload)) || !there(payload))
            continue;
        if (!w && !(w = calloc(1, sizeof(*w)))) {
            ALOG(BL_LOG_WARN, "outbox", "no memory for the waiting backups (%u B)", (unsigned)sizeof(*w));
            break;
        }
        if (!env->begin(env->ctx, e->d_name)) continue;   // its app's
        if (one_box(env, w, e->d_name)) due = true;
        env->end(env->ctx);
    }
    closedir(d);
    if (w) {
        wipe(w, sizeof(*w));
        free(w);
    }
    return due;
}
