// probe_ldn — see probe_ldn.h.
//
// Written from libnx's ldn.h and its documentation of the service, and from
// switchbrew's page on it. What the log never holds: a network's name (SSID), a
// hardware or IP address, a passphrase, a user name, a title id.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "probe_ldn.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <switch.h>

#include "core/pctl_ops.h"
#include "probe_link.h"

#define LINK_PORT        28411
#define LINK_SCENE       0x424C   // "BL": what the scan filters on
#define LINK_NODES       2        // this console and one other
#define OPEN_WAIT_MS     120000u  // T22: for the other console to join, first round
#define NEXT_WAIT_MS     45000u   // both: for the second round
#define SCAN_WAIT_MS     120000u  // T23: for the network to show up, first round
#define SOCKET_WAIT_MS   15000u   // the TCP connection, once on the network
#define JOIN_ATTEMPTS    5
#define WIFI_WAIT_MS     30000u   // for the Wi-Fi to come back by itself
#define WIFI_ASK_MS      20000u   // then after asking the system for it

// Mixed Switch 1 and Switch 2 networks (libnx: LdnProtocol_Unknown3), 20.0.0 and later.
#define LINK_PROTOCOL_MIXED ((LdnProtocol)3)

// ldn wants a passphrase; this one is public, so it protects nothing. The link
// carries a test pattern, and nothing received is kept.
static const char LINK_PASSPHRASE[] = "boreale-probe-direct-link";

typedef struct {
    const ProbeLdnHost *host;
    ProbeLog           *log;
    const char         *id;       // "T22", "T23"
    ProbeLdnRole        role;

    bool exit_locked, awake_set, awake_before;
    bool nifm_open, wifi_before;
    bool ldn_tried, ldn_open, sockets_open;

    LdnSecurityConfig security;
    LdnUserConfig     user;
    LdnNetworkConfig  network;

    // What the watch (link_alive) looks at while something is waited for.
    const char *waiting;          // said every 10 s; NULL while bytes move
    uint64_t    wait_until, said_at, looked_at, progress_at;
    bool        joined, lost;     // the other console seen on the network; the network gone
    LdnState    expect;

    ProbeLinkRoundResult rounds[ProbeLinkRound_Count];
} Link;

static LdnNetworkInfo s_found[0x18];
static LdnNetworkInfo s_info;

static const char *rc_str(Result rc, char *buf, size_t size)
{
    probe_rc_text(rc, buf, size);
    return buf;
}
#define RC(rc) rc_str((rc), (char[48]){0}, 48)

// Every call of the trial leaves its line, whatever it answered.
static Result said(Link *l, const char *call, Result rc)
{
    const char *hint = R_FAILED(rc) ? probe_link_hint(rc) : NULL;
    probe_logl(l->log, R_SUCCEEDED(rc) ? ProbeLevel_Debug : ProbeLevel_Warning, "%s %s rc=%s%s%s", l->id, call, RC(rc),
               hint ? " - " : "", hint ? hint : "");
    return rc;
}

// ---- the parental rule ----

static bool parental_allows(Link *l, char *verdict, size_t cap)
{
    PctlStatus st;
    pctl_status_fetch(&st);
    bool answer_read = false, available = false;
    Result rc = pctl_ops_init();
    if (R_SUCCEEDED(rc)) {
        if (hosversionAtLeast(10, 0, 0)) {
            u8 out = 0;   // IsFreeCommunicationAvailable: read only
            rc = said(l, "pctl 1018 (communication available)", serviceDispatchOut(pctlGetServiceSession_Service(), 1018, out));
            answer_read = R_SUCCEEDED(rc);
            available   = out != 0;
        }
        pctl_ops_exit();
    } else {
        said(l, "pctl session", rc);
    }
    const bool restricted = st.settings_ok && st.settings.free_communication_restriction;
    probe_log(l->log, "%s parental controls: communication setting=%s system_answer=%s", l->id,
              !st.settings_ok ? "unread" : restricted ? "restricted" : "free", !answer_read ? "unread" : available ? "available" : "not available");
    if (st.settings_ok && answer_read && restricted == available)
        probe_logl(l->log, ProbeLevel_Warning, "%s the two parental reads disagree: the setting decides", l->id);

    switch (probe_link_gate(st.settings_ok, restricted, answer_read, available)) {
    case ProbeLinkGate_Allowed: return true;
    case ProbeLinkGate_Restricted:
        probe_logl(l->log, ProbeLevel_Warning, "%s verdict=REFUSED: the parental controls restrict communication with others. Nothing was opened.", l->id);
        snprintf(verdict, cap, "REFUSED (parental controls)");
        return false;
    default:
        probe_logl(l->log, ProbeLevel_Warning, "%s verdict=REFUSED: the parental controls could not be read. Nothing was opened.", l->id);
        snprintf(verdict, cap, "REFUSED (parental controls unread)");
        return false;
    }
}

// ---- the Wi-Fi, before and after ----

static bool wifi_connected(Link *l, const char *when)
{
    NifmInternetConnectionType   type     = (NifmInternetConnectionType)0;
    NifmInternetConnectionStatus status   = (NifmInternetConnectionStatus)0;
    u32                          strength = 0;
    const Result rc = nifmGetInternetConnectionStatus(&type, &strength, &status);
    const bool   up = R_SUCCEEDED(rc) && status == NifmInternetConnectionStatus_Connected;
    if (when)
        probe_log(l->log, "%s network %s: rc=%s connected=%s type=%s bars=%u", l->id, when, RC(rc), up ? "yes" : "no",
                  !up ? "-" : type == NifmInternetConnectionType_Ethernet ? "cable" : "wifi", (unsigned)strength);
    return up;
}

static bool wifi_wait(Link *l, uint32_t wait_ms)
{
    const uint64_t until = l->host->now_ms() + wait_ms;
    while (l->host->now_ms() < until && !l->host->closing()) {
        if (wifi_connected(l, NULL)) return true;
        svcSleepThread(250ULL * 1000000ULL);
    }
    return wifi_connected(l, NULL);
}

static void wifi_return(Link *l)
{
    if (!l->wifi_before) {
        probe_log(l->log, "%s the console was not connected before: nothing to wait for", l->id);
        return;
    }
    const uint64_t start = l->host->now_ms();
    probe_log(l->log, "%s waiting for the network to come back", l->id);
    bool asked = false, back = wifi_wait(l, WIFI_WAIT_MS);
    if (!back && !l->host->closing()) {
        asked = true;
        NifmRequest request;
        if (R_SUCCEEDED(said(l, "nifmCreateRequest", nifmCreateRequest(&request, true)))) {
            said(l, "nifmRequestSubmit", nifmRequestSubmit(&request));
            back = wifi_wait(l, WIFI_ASK_MS);
            nifmRequestCancel(&request);
            nifmRequestClose(&request);
        }
    }
    const unsigned ms = (unsigned)(l->host->now_ms() - start);
    if (back)
        probe_log(l->log, "%s network back after %u ms%s", l->id, ms, asked ? ", once asked for" : ", by itself");
    else
        probe_logl(l->log, ProbeLevel_Error, "%s network not back after %u ms: turn airplane mode on and off, or restart the console", l->id, ms);
    wifi_connected(l, "after");
}

// ---- the watch ----

static uint64_t link_now(void *ctx)
{
    return ((Link *)ctx)->host->now_ms();
}

static bool link_alive(void *ctx)
{
    Link *l = (Link *)ctx;
    if (!l->host->alive()) return false;
    const uint64_t now = l->host->now_ms();
    if (now - l->looked_at >= 500) {
        l->looked_at = now;
        LdnState state = LdnState_None;
        const Result rc = ldnGetState(&state);
        if (R_FAILED(rc) || state != l->expect) {   // the other console closed, a sleep, the radio taken back
            l->lost = true;
            probe_logl(l->log, ProbeLevel_Warning, "%s the link is gone: state rc=%s value=%d, expected %d", l->id, RC(rc), (int)state, (int)l->expect);
            return false;
        }
        if (!l->joined && l->expect == LdnState_AccessPointCreated && R_SUCCEEDED(ldnGetNetworkInfo(&s_info)) && s_info.node_count >= 2) {
            l->joined = true;
            probe_log(l->log, "%s the other console joined (platform=%u)", l->id, (unsigned)s_info.nodes[1].platform);
        }
    }
    if (l->waiting && now - l->said_at >= 10000) {
        l->said_at = now;
        probe_logl(l->log, ProbeLevel_Info, "%s waiting for %s, %u s left (B: stop here)", l->id, l->waiting,
                   (unsigned)(l->wait_until > now ? (l->wait_until - now) / 1000 : 0));
    }
    return true;
}

static void link_progress(void *ctx, uint64_t bytes, uint32_t ms)
{
    Link *l = (Link *)ctx;
    const uint64_t now = l->host->now_ms();
    if (now - l->progress_at < 5000) return;
    l->progress_at = now;
    probe_logl(l->log, ProbeLevel_Verbose, "%s %u MiB in %u ms", l->id, (unsigned)(bytes >> 20), (unsigned)ms);
}

static ProbeLinkHooks link_hooks(Link *l)
{
    return (ProbeLinkHooks){link_now, link_alive, link_progress, l};
}

static void wait_for(Link *l, const char *what, uint32_t ms)
{
    const uint64_t now = l->host->now_ms();
    l->waiting    = what;
    l->wait_until = now + ms;
    l->said_at    = now;
    if (what) probe_log(l->log, "%s waiting for %s, up to %u s (B: stop here)", l->id, what, (unsigned)(ms / 1000));
}

// ---- opening and closing ----

static bool link_open(Link *l, char *verdict, size_t cap)
{
    l->exit_locked = R_SUCCEEDED(said(l, "appletLockExit", appletLockExit()));   // time to close the link if HOME closes the program
    if (hosversionAtLeast(5, 0, 0)) {
        appletIsAutoSleepDisabled(&l->awake_before);
        l->awake_set = R_SUCCEEDED(said(l, "appletSetAutoSleepDisabled(1)", appletSetAutoSleepDisabled(true)));
    }

    l->nifm_open = R_SUCCEEDED(said(l, "nifmInitialize", nifmInitialize(NifmServiceType_User)));
    if (l->nifm_open) {
        l->wifi_before = wifi_connected(l, "before");
        bool radio = true;
        if (R_SUCCEEDED(said(l, "nifmIsWirelessCommunicationEnabled", nifmIsWirelessCommunicationEnabled(&radio))) && !radio) {
            probe_logl(l->log, ProbeLevel_Warning, "%s verdict=REFUSED: airplane mode is on. Turn it off and run again.", l->id);
            snprintf(verdict, cap, "REFUSED (airplane mode)");
            return false;
        }
    }

    l->ldn_tried = true;
    Result rc = said(l, "ldnInitialize(ldn:u)", ldnInitialize(LdnServiceType_User));
    if (R_FAILED(rc)) rc = said(l, "ldnInitialize(ldn:s)", ldnInitialize(LdnServiceType_System));
    if (R_FAILED(rc)) {
        probe_logl(l->log, ProbeLevel_Error, "%s verdict=NO-LDN: no session on the local communication service", l->id);
        snprintf(verdict, cap, "NO-LDN 0x%X", (unsigned)rc);
        return false;
    }
    l->ldn_open = true;
    if (hosversionAtLeast(20, 0, 0)) said(l, "ldnSetProtocol(3, mixed)", ldnSetProtocol(LINK_PROTOCOL_MIXED));
    else probe_log(l->log, "%s firmware below 20.0.0: only another console below 20.0.0 can be linked", l->id);

    SocketInitConfig config = *socketGetDefaultInitConfig();
    config.tcp_tx_buf_size     = 0x40000;
    config.tcp_rx_buf_size     = 0x40000;
    config.tcp_tx_buf_max_size = 0x100000;
    config.tcp_rx_buf_max_size = 0x100000;
    rc = said(l, "socketInitialize(large buffers)", socketInitialize(&config));
    if (R_FAILED(rc)) rc = said(l, "socketInitialize(default)", socketInitializeDefault());
    if (R_FAILED(rc)) {
        probe_logl(l->log, ProbeLevel_Error, "%s verdict=NO-SOCKETS", l->id);
        snprintf(verdict, cap, "NO-SOCKETS 0x%X", (unsigned)rc);
        return false;
    }
    l->sockets_open = true;

    l->security.security_mode   = LdnSecurityMode_Product;
    l->security.passphrase_size = sizeof(LINK_PASSPHRASE) - 1;
    memcpy(l->security.passphrase, LINK_PASSPHRASE, sizeof(LINK_PASSPHRASE) - 1);
    snprintf(l->user.user_name, sizeof(l->user.user_name), "Boreale probe");   // never the account's name
    l->network.intent_id.local_communication_id = -1;   // the running title's, if there is one
    l->network.intent_id.scene_id               = LINK_SCENE;
    l->network.node_count_max                   = LINK_NODES;
    return true;
}

// Off the network, from whatever state a round left it in.
static void link_leave(Link *l)
{
    if (!l->ldn_open) return;
    LdnState state = LdnState_None;
    if (R_FAILED(said(l, "ldnGetState", ldnGetState(&state)))) return;
    if (state == LdnState_AccessPointCreated) said(l, "ldnDestroyNetwork", ldnDestroyNetwork());
    if (state == LdnState_AccessPoint || state == LdnState_AccessPointCreated) said(l, "ldnCloseAccessPoint", ldnCloseAccessPoint());
    if (state == LdnState_StationConnected) said(l, "ldnDisconnect", ldnDisconnect());
    if (state == LdnState_Station || state == LdnState_StationConnected) said(l, "ldnCloseStation", ldnCloseStation());
}

// The one way out: undoes what link_open did, as far as it went.
static void link_close(Link *l)
{
    link_leave(l);
    if (l->sockets_open) socketExit();
    if (l->ldn_open) {
        ldnExit();
        probe_logl(l->log, ProbeLevel_Debug, "%s link closed", l->id);
    }
    if (l->nifm_open) {
        if (l->ldn_tried) wifi_return(l);
        nifmExit();
    }
    if (l->awake_set) said(l, "appletSetAutoSleepDisabled(as before)", appletSetAutoSleepDisabled(l->awake_before));
    if (l->exit_locked) appletUnlockExit();
}

// ---- one round ----

static void say_network(Link *l, unsigned round, const LdnNetworkInfo *info)
{
    l->rounds[round].channel = info->common.channel;
    probe_log(l->log, "%s network: channel=%d link_level=%d consoles=%u/%d security=%u version=%u title=%s", l->id, (int)info->common.channel,
              (int)info->common.link_level, (unsigned)info->node_count, (int)info->node_count_max, (unsigned)info->security_mode,
              (unsigned)info->version, info->network_id.intent_id.local_communication_id ? "set" : "none");
}

static void say_disconnect(Link *l)
{
    LdnDisconnectReason reason = LdnDisconnectReason_None;
    const Result rc = ldnGetDisconnectReason(&reason);
    probe_logl(l->log, ProbeLevel_Info, "%s disconnect reason rc=%s value=%d", l->id, RC(rc), (int)reason);
}

// One direction over `fd`, which is closed here.
static bool transfer(Link *l, unsigned round, ProbeLinkDir dir, int fd)
{
    const bool sends = (dir == ProbeLinkDir_ToJoiner) == (l->role == ProbeLdnRole_Open);
    const char *way  = dir == ProbeLinkDir_ToJoiner ? "to the joining console" : "to the opening console";
    probe_log(l->log, "%s %s, %s: %s %u MiB", l->id, probe_link_round_name(round), way, sends ? "sending" : "receiving",
              (unsigned)(PROBE_LINK_BYTES >> 20));
    const ProbeLinkHooks hooks = link_hooks(l);
    l->waiting     = NULL;
    l->progress_at = l->host->now_ms();
    ProbeLinkResult *r = &l->rounds[round].way[dir];
    if (sends) probe_link_send(fd, PROBE_LINK_BYTES, PROBE_LINK_LIMIT_MS, &hooks, r);
    else       probe_link_receive(fd, PROBE_LINK_BYTES, &hooks, r);
    close(fd);
    const unsigned rate = probe_link_rate(r);
    probe_logl(l->log, probe_link_measured(r) ? ProbeLevel_Info : ProbeLevel_Warning,
               "%s %s, %s: %s bytes=%llu ms=%u intact=%s rate=%u.%u MB/s errno=%d", l->id, probe_link_round_name(round), way,
               probe_link_end_name(r->end), (unsigned long long)r->bytes, (unsigned)r->ms, r->intact ? "yes" : "no", rate / 10u, rate % 10u, r->error);
    return probe_link_measured(r);
}

static void say_socket(Link *l, const char *call, int error)
{
    probe_logl(l->log, ProbeLevel_Warning, "%s %s errno=%d (%s) bsd rc=%s", l->id, call, error, strerror(error), RC(socketGetLastResult()));
}

// T22: opens the network of this round, waits, and serves both directions.
static bool open_round(Link *l, unsigned round)
{
    probe_log(l->log, "%s round %u: opening the network, %s", l->id, round + 1, probe_link_round_name(round));
    if (R_FAILED(said(l, "ldnOpenAccessPoint", ldnOpenAccessPoint()))) return false;
    Result rc;
    if (round == ProbeLinkRound_5GHz) {
        // ldnCreateNetwork drops the channel asked for; the private form, with no
        // address list, makes the same network and keeps it.
        LdnSecurityParameter parameter;
        randomGet(&parameter, sizeof(parameter));
        l->network.channel = PROBE_LINK_5GHZ_CHANNEL;
        rc = said(l, "ldnCreateNetworkPrivate(channel 36)", ldnCreateNetworkPrivate(&l->security, &parameter, &l->user, &l->network, NULL, 0));
    } else {
        l->network.channel = 0;
        rc = said(l, "ldnCreateNetwork", ldnCreateNetwork(&l->security, &l->user, &l->network));
    }
    if (R_FAILED(rc)) return false;
    l->expect = LdnState_AccessPointCreated;
    l->joined = l->lost = false;

    uint8_t advert[PROBE_LINK_ADVERT_SIZE];
    probe_link_advert(advert, round);
    if (R_FAILED(said(l, "ldnSetAdvertiseData", ldnSetAdvertiseData(advert, sizeof(advert))))) return false;
    if (R_FAILED(said(l, "ldnGetNetworkInfo", ldnGetNetworkInfo(&s_info)))) return false;
    say_network(l, round, &s_info);
    LdnIpv4Address addr = {0};
    LdnSubnetMask  mask = {0};
    if (R_FAILED(said(l, "ldnGetIpv4Address", ldnGetIpv4Address(&addr, &mask)))) return false;

    uint16_t  port     = LINK_PORT;
    const int listener = probe_link_listen(addr.addr, &port);
    if (listener < 0) {
        say_socket(l, "listen", errno);
        return false;
    }
    const ProbeLinkHooks hooks = link_hooks(l);
    const uint32_t wait = round ? NEXT_WAIT_MS : OPEN_WAIT_MS;
    wait_for(l, "the other console (T23 there)", wait);
    unsigned measured = 0;
    for (unsigned i = 0; i < ProbeLinkDir_Count; i++) {
        const int fd = probe_link_accept(listener, i ? SOCKET_WAIT_MS : wait, &hooks);
        if (fd < 0) {
            say_socket(l, "accept", errno);
            break;
        }
        l->rounds[round].linked = true;
        unsigned     said_round = 0;
        ProbeLinkDir dir        = ProbeLinkDir_ToJoiner;
        const ProbeLinkEnd e = probe_link_hello_read(fd, &said_round, &dir, &hooks);
        if (e != ProbeLinkEnd_Done || said_round != round) {
            probe_logl(l->log, ProbeLevel_Warning, "%s not the transfer expected: %s", l->id, probe_link_end_name(e));
            close(fd);
            break;
        }
        if (!transfer(l, round, dir, fd)) break;
        measured++;
    }
    l->waiting = NULL;
    close(listener);
    if (l->lost || !measured) say_disconnect(l);
    if (measured) svcSleepThread(1000ULL * 1000000ULL);   // the last bytes reach the other side before the network goes
    link_leave(l);
    return measured == ProbeLinkDir_Count;
}

// T23: one look for the network of this round; its index in s_found, or -1.
static int scan_once(Link *l, unsigned round, bool say)
{
    LdnScanFilter filter;
    memset(&filter, 0, sizeof(filter));
    filter.network_id.intent_id.scene_id = LINK_SCENE;
    filter.flags                         = LdnScanFilterFlag_SceneId;   // two titles, two ids: only the scene is common
    for (unsigned form = 0; form < (round == ProbeLinkRound_5GHz ? 2u : 1u); form++) {
        s32 count = 0;
        const s32 max = (s32)(sizeof(s_found) / sizeof(s_found[0]));
        const Result rc = form ? ldnScanPrivate(PROBE_LINK_5GHZ_CHANNEL, &filter, s_found, max, &count) : ldnScan(0, &filter, s_found, max, &count);
        if (say || R_FAILED(rc)) {
            said(l, form ? "ldnScanPrivate(channel 36)" : "ldnScan", rc);
            probe_logl(l->log, ProbeLevel_Verbose, "%s scan found=%d", l->id, (int)count);
        }
        if (R_FAILED(rc)) continue;
        for (s32 i = 0; i < count && i < max; i++) {
            const size_t size = s_found[i].advertise_data_size;
            if (size > sizeof(s_found[i].advertise_data) || probe_link_advert_round(s_found[i].advertise_data, size) != (int)round) continue;
            probe_log(l->log, "%s found by %s", l->id, form ? "the scan of channel 36" : "the ordinary scan");
            return (int)i;
        }
    }
    return -1;
}

// T23: finds the network of this round, joins it and asks for both directions.
static bool join_round(Link *l, unsigned round)
{
    probe_log(l->log, "%s round %u: looking for the network, %s", l->id, round + 1, probe_link_round_name(round));
    if (R_FAILED(said(l, "ldnOpenStation", ldnOpenStation()))) return false;
    l->expect = LdnState_Station;
    l->lost   = false;

    const uint32_t wait = round ? NEXT_WAIT_MS : SCAN_WAIT_MS;
    wait_for(l, "the other console's network (T22 there)", wait);
    bool     connected = false;
    unsigned attempts  = 0;
    for (bool first = true; !connected && attempts < JOIN_ATTEMPTS; first = false) {
        if (!link_alive(l)) break;
        if (l->host->now_ms() >= l->wait_until) {
            probe_logl(l->log, ProbeLevel_Warning, "%s no network of the other console was seen", l->id);
            break;
        }
        const int at = scan_once(l, round, first);
        if (at < 0) {
            svcSleepThread(300ULL * 1000000ULL);
            continue;
        }
        attempts++;
        say_network(l, round, &s_found[at]);
        connected = R_SUCCEEDED(said(l, "ldnConnect", ldnConnect(&l->security, &l->user, 0, 0, &s_found[at])));
        if (!connected) {
            say_disconnect(l);
            svcSleepThread(500ULL * 1000000ULL);
        }
    }
    l->waiting = NULL;
    if (!connected) {
        link_leave(l);
        return false;
    }
    l->rounds[round].linked = true;
    l->expect               = LdnState_StationConnected;
    probe_log(l->log, "%s joined at attempt %u", l->id, attempts);

    unsigned measured = 0;
    LdnIpv4Address addr = {0};
    LdnSubnetMask  mask = {0};
    if (R_SUCCEEDED(said(l, "ldnGetNetworkInfo", ldnGetNetworkInfo(&s_info))) && R_SUCCEEDED(said(l, "ldnGetIpv4Address", ldnGetIpv4Address(&addr, &mask)))) {
        say_network(l, round, &s_info);
        const uint32_t opener = s_info.nodes[0].ip_addr.addr;   // the opening console is always the first node
        const ProbeLinkHooks hooks = link_hooks(l);
        for (unsigned d = 0; d < ProbeLinkDir_Count; d++) {
            const int fd = probe_link_connect(opener, LINK_PORT, SOCKET_WAIT_MS, &hooks);
            if (fd < 0) {
                say_socket(l, "connect", errno);
                break;
            }
            const ProbeLinkEnd e = probe_link_hello_send(fd, round, (ProbeLinkDir)d, &hooks);
            if (e != ProbeLinkEnd_Done) {
                probe_logl(l->log, ProbeLevel_Warning, "%s hello: %s", l->id, probe_link_end_name(e));
                close(fd);
                break;
            }
            if (!transfer(l, round, (ProbeLinkDir)d, fd)) break;
            measured++;
        }
    }
    if (measured < ProbeLinkDir_Count) say_disconnect(l);
    link_leave(l);
    return measured == ProbeLinkDir_Count;
}

// ---- the trial ----

void probe_ldn_run(ProbeLdnRole role, const ProbeLdnHost *host, char *verdict, size_t cap)
{
    static Link link;
    Link *l = &link;
    memset(l, 0, sizeof(*l));
    l->host = host;
    l->log  = host->log;
    l->role = role;
    l->id   = role == ProbeLdnRole_Open ? "T22" : "T23";
    const u32 hos = hosversionGet();
    probe_log(l->log, "%s applet_type=%d hos=%u.%u.%u", l->id, (int)appletGetAppletType(), (unsigned)HOSVER_MAJOR(hos), (unsigned)HOSVER_MINOR(hos),
              (unsigned)HOSVER_MICRO(hos));
    if (!parental_allows(l, verdict, cap)) return;   // nothing opened, nothing to undo

    if (link_open(l, verdict, cap)) {
        for (unsigned round = 0; round < ProbeLinkRound_Count; round++) {
            const bool whole = role == ProbeLdnRole_Open ? open_round(l, round) : join_round(l, round);
            if (!whole && !l->rounds[round].linked) {   // nobody there: the next round would only wait again
                link_leave(l);
                break;
            }
            if (!host->alive()) break;
        }
        probe_link_summary(l->rounds, ProbeLinkRound_Count, verdict, cap);
        probe_log(l->log, "%s verdict=%s (to the joining console / to the opening console)", l->id, verdict);
    }
    link_close(l);
}
