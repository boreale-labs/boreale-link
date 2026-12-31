// Relay demo: another author's homebrew on boreale-link's relay (docs/relay.md).
// It asks the agent for a session, waits for a parent to allow it, publishes a
// retained document and shows the orders it receives.
//
//   A  publish the document again      +  quit
//
// To send it an order, publish to <prefix>/<console id>/relaydemo/message/set.
// To have it wait while the demo is closed, publish it retained, with the time
// it was sent: {"ts":1798000000,"text":"hello"}.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <switch.h>

#include "bl_relay_nx.h"

#define MODULE  "relaydemo"    // your level under the console's topics: pick your own (docs/relay.md)
#define NAME    "Relay demo"   // what the parent reads
#define VERSION "1.0.0"

#define RETRY_NS 5000000000ULL   // between two asks while refused
#define POLL_NS  250000000ULL    // between two looks for an order

static BlRelayOpenReply s_reply;
static int              s_sent;

// The reasons that no wait can change: the app, or the agent, must be updated.
static bool hopeless(uint16_t reason)
{
    return reason == BlRelayReason_AppTooOld || reason == BlRelayReason_AgentTooOld ||
           reason == BlRelayReason_NameInvalid || reason == BlRelayReason_NameReserved;
}

// Every document of yours carries a `schema`, so that its readers can tell
// whether they know it.
static void publish_state(void)
{
    if (!(s_reply.features & BL_RELAY_FEATURE_PUBLISH) && s_reply.protocol) {
        printf("Not allowed to publish.\n");
        return;
    }
    char doc[64];
    const int n = snprintf(doc, sizeof(doc), "{\"schema\":1,\"sent\":%d}", s_sent + 1);
    const uint32_t rc = bl_relay_publish("state", doc, (size_t)n, true);
    if (rc == 0) printf("Handed to the agent: state %s\n", doc), s_sent++;
    else if (rc == BL_RELAY_RC_FULL) printf("The agent has no room yet: try again.\n");
    else printf("Not published (0x%x).\n", (unsigned)rc);
}

// An order is handed once, so keep what you need of it. One that waited at the
// broker says when it was sent in its `ts` (the agent only hands you a fresh
// one).
static void show_order(const BlRelayInOrder *order)
{
    char text[BL_RELAY_ORDER_MAX + 1];
    const size_t n = order->payload_len < BL_RELAY_ORDER_MAX ? order->payload_len : BL_RELAY_ORDER_MAX;
    memcpy(text, order->payload, n);
    text[n] = '\0';
    printf("Order %s: %s\n", order->sub, text);
    if (!order->retained) return;
    const char *ts = strstr(text, "\"ts\":");   // a real app parses its JSON
    const long long ago = ts ? (long long)time(NULL) - atoll(ts + 5) : 0;
    printf("  (sent %lld min ago, while the demo was closed)\n", ago > 0 ? ago / 60 : 0);
}

static bool open_session(void)
{
    uint32_t result = 0;
    if (!bl_relay_open_app(MODULE, VERSION, NAME, BL_RELAY_FEATURE_PUBLISH | BL_RELAY_FEATURE_ORDERS |
                           BL_RELAY_FEATURE_RETAINED, &s_reply, &result))
        return false;
    printf("Connected. Console %s, topics <prefix>/%s/%s/...\n", s_reply.console_id, s_reply.console_id, MODULE);
    publish_state();
    return true;
}

int main(void)
{
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    printf("Relay demo. A: publish, +: quit.\n\n");

    uint64_t next_try = 0, next_poll = 0;
    uint16_t said = 0xffff;   // the last reason printed
    bool gave_up = false;

    while (appletMainLoop()) {
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus) break;
        const uint64_t now = armTicksToNs(armGetSystemTick());

        if (!bl_relay_connected()) {
            if (!gave_up && now >= next_try) {
                next_try = now + RETRY_NS;
                if (open_session()) {
                    said = BlRelayReason_Ok;
                } else if (!bl_relay_available()) {
                    if (said != 0xfffe) printf("No agent with the link: install or update the agent.\n");
                    said = 0xfffe;
                } else {
                    if (said != s_reply.reason) printf("%s\n", bl_relay_reason_text(s_reply.reason));
                    said = s_reply.reason;
                    gave_up = hopeless(s_reply.reason);
                }
            }
            // Refused: stop there. Do not read link.conf to go around it.
        } else {
            if (down & HidNpadButton_A) publish_state();
            if (now >= next_poll) {
                next_poll = now + POLL_NS;
                BlRelayInOrder order;
                bool got = false;
                if (bl_relay_pop_order(&order, &got) == BL_RELAY_RC_NO_SESSION) {
                    bl_relay_close();   // the parent took the agreement back
                } else if (got) {
                    show_order(&order);
                }
            }
        }

        consoleUpdate(NULL);
    }

    bl_relay_close();
    consoleExit(NULL);
    return 0;
}
