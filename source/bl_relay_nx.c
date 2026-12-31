// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_relay_nx.h"

#include <stdio.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>

static Service s_srv;
static bool    s_open;

// Atmosphère's sm answers whether a service is registered (command 65100, as
// libstratosphere's smAtmosphereHasService).
static bool has_service(const char *name)
{
    const SmServiceName n = smEncodeName(name);
    u8 has = 0;
    const Result rc = hosversionAtLeast(12, 0, 0) ? tipcDispatchInOut(smGetServiceSessionTipc(), 65100, n, has)
                                                  : serviceDispatchInOut(smGetServiceSession(), 65100, n, has);
    return R_SUCCEEDED(rc) && has;
}

// ---- a Switch 2 (kaiHEN) ----
// No service there: the agent is a plugin, opened through HEN. The commands of
// HEN's homebrew session (libkaihen/include/kaihen/protocol.h) are sent here:
// the devkit's headers have none, and a Switch 1 build runs on a Switch 2 too.
#define RO_HOMEBREW_SESSION 65004
#define HEN_PLUGIN_COUNT    20
#define HEN_PLUGIN_NAME     21
#define HEN_PLUGIN_OPEN     22
#define HEN_PLUGINS_MAX     64

typedef struct {
    char name[64];
} HenName;

// kaiHEN's loader hands homebrews its own `ldr:ro` session. Atmosphère's gives
// none, so nothing below runs on a Switch 1.
static bool on_kaihen(void)
{
    return smGetServiceOverride(smEncodeName("ldr:ro")) != INVALID_HANDLE;
}

static Result hen_session(Service *out)
{
    Service ro;
    serviceCreate(&ro, smGetServiceOverride(smEncodeName("ldr:ro")));
    ro.own_handle = 0;   // the loader's: not to be closed
    Handle session = INVALID_HANDLE;
    const u64 pid = 0;
    const Result rc = serviceDispatchIn(&ro, RO_HOMEBREW_SESSION, pid, .in_send_pid = true,
                                        .out_handle_attrs = { SfOutHandleAttr_HipcCopy }, .out_handles = &session);
    if (R_SUCCEEDED(rc)) serviceCreate(out, session);
    return rc;
}

static bool plugin_published(void)
{
    Service hen;
    if (R_FAILED(hen_session(&hen))) return false;
    bool found = false;
    u32 count = 0;
    if (R_FAILED(serviceDispatchOut(&hen, HEN_PLUGIN_COUNT, count))) count = 0;
    for (u32 i = 0; !found && i < count && i < HEN_PLUGINS_MAX; i++) {
        HenName n;
        memset(&n, 0, sizeof(n));
        if (R_FAILED(serviceDispatchInOut(&hen, HEN_PLUGIN_NAME, i, n))) break;
        n.name[sizeof(n.name) - 1] = '\0';
        found = strcmp(n.name, BL_RELAY_PLUGIN) == 0;
    }
    serviceClose(&hen);
    return found;
}

static Result plugin_open(Service *out)
{
    Service hen;
    Result rc = hen_session(&hen);
    if (R_FAILED(rc)) return rc;
    HenName n;
    memset(&n, 0, sizeof(n));
    snprintf(n.name, sizeof(n.name), "%s", BL_RELAY_PLUGIN);
    Handle session = INVALID_HANDLE;
    rc = serviceDispatchIn(&hen, HEN_PLUGIN_OPEN, n, .out_handle_attrs = { SfOutHandleAttr_HipcCopy },
                           .out_handles = &session);
    serviceClose(&hen);
    if (R_FAILED(rc)) return rc;
    serviceCreate(out, session);
    rc = serviceDispatch(out, BlRelayCmd_Attach);
    if (R_FAILED(rc)) serviceClose(out);   // a plugin from before the relay
    return rc;
}

// ---- the agent, wherever it is ----

static bool agent_there(void)
{
    return on_kaihen() ? plugin_published() : has_service(BL_RELAY_SERVICE);
}

static Result agent_session(Service *srv)
{
    return on_kaihen() ? plugin_open(srv) : smGetService(srv, BL_RELAY_SERVICE);
}

// A call that failed because the agent went away ends the session.
static Result checked(Result rc)
{
    if (R_FAILED(rc) && R_MODULE(rc) == Module_Kernel) bl_relay_close();
    return rc;
}

bool bl_relay_available(void)
{
    return s_open || agent_there();
}

// Hello, for an agent from before Open: `r` filled with what it says.
static bool say_hello(const char *module, const char *version, BlRelayOpenReply *r, uint32_t *result)
{
    BlRelayHello hello;
    BlRelayHelloReply said;
    memset(&hello, 0, sizeof(hello));
    memset(&said, 0, sizeof(said));
    hello.protocol = 1;
    snprintf(hello.module, sizeof(hello.module), "%s", module);
    snprintf(hello.version, sizeof(hello.version), "%s", version);
    const Result rc = checked(serviceDispatchInOut(&s_srv, BlRelayCmd_Hello, hello, said));
    if (result) *result = rc;
    if (R_FAILED(rc) || !said.accepted) return false;
    r->protocol = 1;
    r->reason = BlRelayReason_Ok;
    r->features = BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED;
    memcpy(r->console_id, said.console_id, sizeof(r->console_id));
    r->online = said.online;
    // Hello's field cut a full build's version: the agent gets the whole one apart.
    // An agent from before the command answers "unknown": it keeps the cut one.
    if (strlen(version) >= BL_RELAY_WIRE_VERSION_MAX && strlen(version) < BL_RELAY_VERSION_MAX) {
        serviceDispatch(&s_srv, BlRelayCmd_SetVersion, .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
                        .buffers = { { version, strlen(version) } });
    }
    return true;
}

bool bl_relay_open_app(const char *module, const char *version, const char *name, uint32_t features,
                       BlRelayOpenReply *reply, uint32_t *result)
{
    BlRelayOpenReply local;
    BlRelayOpenReply *r = reply ? reply : &local;
    memset(r, 0, sizeof(*r));
    r->size = sizeof(*r);
    r->reason = BlRelayReason_Unsaid;
    if (result) *result = 0;
    const BlRelayReason bad = bl_relay_module_reason(module);
    if (bad != BlRelayReason_Ok) {
        r->reason = (uint16_t)bad;
        return false;
    }
    if (!s_open) {
        if (!agent_there()) return false;
        const Result rc = agent_session(&s_srv);
        if (result) *result = rc;
        if (R_FAILED(rc)) return false;
        s_open = true;
    }
    BlRelayOpen in;
    uint8_t out[sizeof(BlRelayOpenReply)];
    memset(&in, 0, sizeof(in));
    memset(out, 0, sizeof(out));
    in.size = sizeof(in);
    in.min_protocol = BL_RELAY_PROTOCOL_MIN;
    in.max_protocol = BL_RELAY_PROTOCOL;
    in.features = features;
    snprintf(in.module, sizeof(in.module), "%s", module);
    snprintf(in.version, sizeof(in.version), "%s", version ? version : "");
    snprintf(in.name, sizeof(in.name), "%s", name ? name : "");
    // The kernel writes this process's id beside the request: the agent will tell
    // programs apart by it.
    const Result rc = checked(serviceDispatch(&s_srv, BlRelayCmd_Open,
                                              .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias,
                                                                SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
                                              .buffers = { { &in, sizeof(in) }, { out, sizeof(out) } },
                                              .in_send_pid = true));
    if (result) *result = rc;
    bool ok = false;
    if (R_SUCCEEDED(rc)) {
        BlRelayOpenReply said;
        if (bl_relay_open_reply_read(out, sizeof(out), &said)) {
            *r = said;
            ok = said.reason == BlRelayReason_Ok;
        }
    } else if (s_open) {
        ok = say_hello(module, version ? version : "", r, result);   // an agent from before Open
    }
    if (!ok) bl_relay_close();   // nothing more to say on this session
    return ok;
}

bool bl_relay_open(const char *module, const char *version, BlRelayHelloReply *reply, uint32_t *result)
{
    BlRelayOpenReply r;
    const bool ok = bl_relay_open_app(module, version, NULL, BL_RELAY_FEATURE_ORDERS | BL_RELAY_FEATURE_RETAINED, &r, result);
    if (reply) {
        memset(reply, 0, sizeof(*reply));
        reply->protocol = r.protocol;
        memcpy(reply->console_id, r.console_id, sizeof(reply->console_id));
        reply->online = r.online;
        reply->accepted = ok ? 1 : 0;
    }
    return ok;
}

bool bl_relay_connected(void)
{
    return s_open;
}

void bl_relay_close(void)
{
    if (!s_open) return;
    serviceDispatch(&s_srv, BlRelayCmd_Close);   // the agent frees the session either way
    serviceClose(&s_srv);
    s_open = false;
}

uint32_t bl_relay_publish(const char *sub, const void *payload, size_t len, bool retained)
{
    if (!s_open) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    uint8_t buf[1 + BL_RELAY_SUB_MAX + BL_RELAY_PAYLOAD_MAX];
    const size_t n = bl_relay_encode_publish(sub, payload, len, retained, buf, sizeof(buf));
    if (!n) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    return checked(serviceDispatch(&s_srv, BlRelayCmd_Publish, .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
                                   .buffers = { { buf, n } }));
}

uint32_t bl_relay_pop_order(BlRelayInOrder *out, bool *got)
{
    memset(out, 0, sizeof(*out));
    *got = false;
    if (!s_open) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    u32 n = 0;
    const Result rc = checked(serviceDispatchOut(&s_srv, BlRelayCmd_PopOrder, n,
                                                 .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
                                                 .buffers = { { out->buf, sizeof(out->buf) } }));
    if (R_FAILED(rc) || n == 0) return rc;
    // The agent's answer is read like anything from another process: what does not parse is dropped.
    if (n <= sizeof(out->buf) &&
        bl_relay_decode_order(out->buf, n, &out->sub, &out->payload, &out->payload_len, &out->retained)) {
        out->confirm = (out->buf[0] & 2) != 0;
        *got = true;
    }
    return rc;
}

uint32_t bl_relay_status(BlRelayStatus *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_open) return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    return checked(serviceDispatchOut(&s_srv, BlRelayCmd_Status, *out));
}

// A session for one control call: no module, no Hello.
static Result control_open(Service *srv)
{
    if (!agent_there()) return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    return agent_session(srv);
}

uint32_t bl_relay_info(BlRelayInfo *out)
{
    memset(out, 0, sizeof(*out));
    Service srv;
    Result rc = control_open(&srv);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatchOut(&srv, BlRelayCmd_Info, *out);
    serviceClose(&srv);
    return rc;
}

uint32_t bl_relay_agent_version(char *out, size_t cap)
{
    if (cap) out[0] = '\0';
    Service srv;
    Result rc = control_open(&srv);
    if (R_FAILED(rc)) return rc;
    char buf[BL_RELAY_VERSION_MAX];
    memset(buf, 0, sizeof(buf));
    rc = serviceDispatch(&srv, BlRelayCmd_InfoVersion, .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
                         .buffers = { { buf, sizeof(buf) } });
    serviceClose(&srv);
    if (R_SUCCEEDED(rc) && cap) {
        buf[sizeof(buf) - 1] = '\0';
        snprintf(out, cap, "%s", buf);
    }
    return rc;
}

uint32_t bl_relay_shutdown(void)
{
    Service srv;
    Result rc = control_open(&srv);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&srv, BlRelayCmd_Shutdown);
    serviceClose(&srv);
    return rc;
}

uint32_t bl_relay_resume(void)
{
    Service srv;
    Result rc = control_open(&srv);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&srv, BlRelayCmd_Resume);
    serviceClose(&srv);
    return rc;
}

// The hold lives as long as its session: one of its own, apart from the
// module's and from the control calls'.
static Service s_hold;
static bool    s_holding;

uint32_t bl_relay_outbox_hold(const char *homebrew, bool *busy)
{
    *busy = false;
    if (!s_holding) {
        const Result rc = control_open(&s_hold);
        if (R_FAILED(rc)) return rc;
        s_holding = true;
    }
    u32 at_it = 0;
    const Result rc = serviceDispatchOut(&s_hold, BlRelayCmd_OutboxHold, at_it,
                                         .buffer_attrs = { SfBufferAttr_In | SfBufferAttr_HipcMapAlias },
                                         .buffers = { { homebrew, strlen(homebrew) + 1 } });
    if (R_SUCCEEDED(rc)) *busy = at_it != 0;
    else bl_relay_outbox_release();
    return rc;
}

void bl_relay_outbox_release(void)
{
    if (!s_holding) return;
    serviceClose(&s_hold);   // the agent drops the session's holds
    s_holding = false;
}

#else   // not the console: no agent

bool bl_relay_available(void)
{
    return false;
}

bool bl_relay_open(const char *module, const char *version, BlRelayHelloReply *reply, uint32_t *result)
{
    (void)module;
    (void)version;
    if (reply) memset(reply, 0, sizeof(*reply));
    if (result) *result = 0;
    return false;
}

bool bl_relay_open_app(const char *module, const char *version, const char *name, uint32_t features,
                       BlRelayOpenReply *reply, uint32_t *result)
{
    (void)module;
    (void)version;
    (void)name;
    (void)features;
    if (reply) {
        memset(reply, 0, sizeof(*reply));
        reply->reason = BlRelayReason_Unsaid;
    }
    if (result) *result = 0;
    return false;
}

bool bl_relay_connected(void)
{
    return false;
}

void bl_relay_close(void) {}

uint32_t bl_relay_publish(const char *sub, const void *payload, size_t len, bool retained)
{
    (void)sub;
    (void)payload;
    (void)len;
    (void)retained;
    return 1;
}

uint32_t bl_relay_pop_order(BlRelayInOrder *out, bool *got)
{
    memset(out, 0, sizeof(*out));
    *got = false;
    return 1;
}

uint32_t bl_relay_status(BlRelayStatus *out)
{
    memset(out, 0, sizeof(*out));
    return 1;
}

uint32_t bl_relay_info(BlRelayInfo *out)
{
    memset(out, 0, sizeof(*out));
    return 1;
}

uint32_t bl_relay_agent_version(char *out, size_t cap)
{
    if (cap) out[0] = '\0';
    return 1;
}

uint32_t bl_relay_shutdown(void)
{
    return 1;
}

uint32_t bl_relay_resume(void)
{
    return 1;
}

uint32_t bl_relay_outbox_hold(const char *homebrew, bool *busy)
{
    (void)homebrew;
    *busy = false;
    return 1;
}

void bl_relay_outbox_release(void) {}

#endif
