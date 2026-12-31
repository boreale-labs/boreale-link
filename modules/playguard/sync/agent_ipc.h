// agent_ipc — the pg:agent service between PlayGuard and the agent sysmodule
// (docs/sync-protocol.md, "IPC service"). The agent is the only MQTT client
// while it runs; PlayGuard, while open, pushes what it reads of the console
// and carries out the orders the agent hands it. Command ids and the fixed
// structures below are the wire format of both sides (same compiler, same
// ABI: aarch64). The IPC message itself holds 256 bytes: JSON documents,
// logs, orders and the status travel in mapped buffers.
//
// A session open means PlayGuard runs; in the foreground it is the only
// process that reads pctl (the agent publishes what it pushes); in the
// background, or once the session closes (exit or crash), the agent reads the
// console again by itself, and carries out the orders and the local rules.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sync_apply.h"
#include "sync_engine.h"
#include "sync_exec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AGENT_SERVICE_NAME "pg:agent"
// 2: the 1.0.0 layout (sd:/config/playguard, each system's files in
// nand/<system>/sync/). 3: PushGames. 4: those files in
// sd:/config/boreale/playguard. An agent of another protocol is refused, and
// PlayGuard offers the one it carries.
#define AGENT_PROTOCOL     4
// The size of each structure exchanged (and of the ones they embed), checked
// at build time below: a change to any of them fails the build until it is
// written here and AGENT_PROTOCOL goes up. AgentHello and AgentHelloReply
// never change: they are how two protocols find out they differ.
#define AGENT_SIZE_HELLO        28
#define AGENT_SIZE_HELLO_REPLY  44
#define AGENT_SIZE_ORDER        212
#define AGENT_SIZE_RESULT       12
#define AGENT_SIZE_STATUS       304
#define AGENT_SIZE_RECORDS      42
#define AGENT_SIZE_SYNC_INTENT  68
#define AGENT_SIZE_SYNC_STATUS  264
#define AGENT_SIZE_SYNC_RECORDS 34
#define AGENT_SIZE_ASK_TIME     4
#define AGENT_SIZE_TIME_REQUEST 32
// The version fields of AgentHello, AgentHelloReply and AgentStatus: frozen
// at 24 (they are how two protocols find out they differ), so a full build
// ("1.10.0-dev.12345+abcdef0", 24 characters) is cut to 23 there. The whole
// version travels apart, in a buffer (AgentCmd_SetAppVersion, GetVersion):
// the sizes above stay, AGENT_PROTOCOL with them, and an agent or a PlayGuard
// from before those commands (answering AGENT_RC_UNKNOWN_CMD) keeps the cut one.
#define AGENT_WIRE_VERSION_MAX 24
// Everywhere else (the agent's memory, the registry, the capabilities).
#define AGENT_VERSION_MAX  SYNC_VERSION_MAX
#define AGENT_ORDERS_MAX   SYNC_QUEUE_MAX
// The ring holds the lines of bl_log.h's format ("HH:MM:SS.mmm L module text"); the
// journal file on the card keeps them whole (BL_LOG_LINE_MAX), this copy is cut.
#define AGENT_LOG_LINES    150
#define AGENT_LOG_LINE     160

// The agent's results ("module" 412 in the Result encoding).
#define AGENT_RC(desc)        ((uint32_t)(412u | ((uint32_t)(desc) << 9)))
#define AGENT_RC_UNKNOWN_CMD  AGENT_RC(1)
#define AGENT_RC_BAD_INPUT    AGENT_RC(2)
#define AGENT_RC_TOO_LARGE    AGENT_RC(3)
#define AGENT_RC_PROTOCOL     AGENT_RC(4)
#define AGENT_RC_NO_SESSION   AGENT_RC(5)
#define AGENT_RC_FULL         AGENT_RC(6)   // no room: try again later
#define AGENT_RC_DENIED       AGENT_RC(7)   // bl:link: not one of the rights the parent gave

typedef enum {
    AgentCmd_Hello           = 0,   // in AgentHello, out AgentHelloReply
    AgentCmd_SetForeground   = 1,   // in u8
    AgentCmd_PushState       = 2,   // in buffer: the state document
    AgentCmd_PushActivity    = 3,   // in buffer: today's activity
    AgentCmd_PushNames       = 4,   // in buffer: the names document
    AgentCmd_PushWeek        = 5,   // in buffer: the week document
    AgentCmd_PushFinal       = 6,   // in buffer: "YYYY-MM-DD\n" then a finished day's activity
    AgentCmd_PopOrder        = 7,   // out buffer: AgentOrder (id 0: none waiting)
    AgentCmd_OrderResult     = 8,   // in AgentResult
    AgentCmd_SyncNow         = 9,
    AgentCmd_GetStatus       = 10,  // out buffer: AgentStatus
    AgentCmd_GetRecords      = 12,  // out AgentRecords
    AgentCmd_ReloadConfig    = 13,  // sync.conf and nro_state.txt changed
    AgentCmd_GetLog          = 14,  // out buffer: the last lines, oldest first, one per line
    AgentCmd_PushGames       = 16,  // in buffer: the games document
    AgentCmd_SetAppVersion   = 17,  // in buffer: PlayGuard's whole version (after Hello; Hello's copy may be cut)
    AgentCmd_GetVersion      = 18,  // out buffer: the agent's whole version, NUL-terminated (no session needed)
    // in u8 1, after Hello: this PlayGuard can ask the parent about an order
    // for the group of linked consoles (SyncIntent_GroupOfflineCap,
    // SyncIntent_GroupBonusTime). Under "ask" the agent then hands it over;
    // PlayGuard only asks and answers (OrderResult: applied, or
    // not_confirmed), it writes nothing: the agent writes group.json. Without
    // this, such an order is never handed over. An agent from before answers
    // AGENT_RC_UNKNOWN_CMD. Forgotten at each Hello and at the session's end.
    AgentCmd_ConfirmsGroup   = 19,
    // out u32: 1 when this agent reads a sealed password in link.conf
    // (bl_link_conf_seal), no session needed. 0 on a Switch 2 and without the
    // console's key; an agent from before answers AGENT_RC_UNKNOWN_CMD: an app
    // seals on a 1 only.
    AgentCmd_SealedLink      = 20,
    // in u8 1, after Hello: this PlayGuard asks on the console for an order
    // whose AgentOrder.confirm is set, whatever its policy. Without this, the
    // agent keeps such an order waiting when the policy is "auto" (the broker
    // is public and without TLS). An agent from before answers
    // AGENT_RC_UNKNOWN_CMD. Forgotten as ConfirmsGroup is.
    AgentCmd_ConfirmsOrders  = 21,
    // The child's time request (sync_ask.h), which the agent keeps and
    // publishes. After Hello. An agent from before answers
    // AGENT_RC_UNKNOWN_CMD: PlayGuard then offers to update it.
    AgentCmd_AskTime         = 22,  // in AgentAskTime: the child asks; taken at the loop's next turn (GetTimeRequest's `serial` moves)
    AgentCmd_GiveTime        = 23,  // in u16: minutes of extra time given on the console itself (a waiting request is granted)
    AgentCmd_GetTimeRequest  = 24,  // out AgentTimeRequest
} AgentCmd;

typedef struct {
    uint16_t minutes;
    uint8_t  limited_today;   // today has a limit (PlayGuard reads the console while in front)
    uint8_t  pad;
} AgentAskTime;

// The request as the agent has it, for the child view. Without a request,
// `status` is 0 (SyncAsk_None).
typedef struct {
    uint64_t ts;            // made, POSIX seconds
    uint16_t minutes;       // asked
    uint16_t granted_min;
    uint8_t  status;        // SyncAskStatus
    uint8_t  enabled;       // "Time requests" is on
    uint8_t  block;         // SyncAskBlock: why none can be made now (today taken as limited)
    uint8_t  refused;       // SyncAskBlock of the last AskTime, 0 when it made the request
    char     id[9];
    uint8_t  pad[3];
    uint32_t serial;        // AskTime commands carried out since the agent started
} AgentTimeRequest;

// Frozen across protocols, as is its reply: any PlayGuard must be able to
// say hello to any agent and learn its protocol. The agent reads `protocol`
// from a Hello of any size.
typedef struct {
    uint32_t protocol;
    char     version[AGENT_WIRE_VERSION_MAX];   // PlayGuard's, cut at 23
} AgentHello;

// Always answered with success (a reply that comes with an error is not
// delivered): `accepted` says whether PlayGuard got its session (0: another
// protocol, PlayGuard offers to update the agent). Frozen, as AgentHello.
typedef struct {
    uint32_t protocol;
    char     version[AGENT_WIRE_VERSION_MAX];   // the agent's, cut at 23
    char     console_id[SYNC_ID_LEN + 1];
    uint8_t  online;
    uint8_t  accepted;
    uint8_t  pad[5];
} AgentHelloReply;

// An order the agent hands PlayGuard (the engine already parsed it, and
// merged several limit orders into one: the intent is what to carry out).
typedef struct {
    uint32_t   id;          // 0: no order waiting
    uint8_t    retained;
    uint8_t    confirm;     // ask on the console first (AgentCmd_ConfirmsOrders)
    uint8_t    pad[2];
    char       entity[SYNC_ENTITY_MAX];
    char       payload[SYNC_PAYLOAD_MAX];
    SyncIntent intent;
} AgentOrder;

typedef struct {
    uint32_t id;
    uint32_t rc;
    uint8_t  applied, changed, reason, relock_failed;
} AgentResult;

typedef struct {
    SyncStatus link;
    uint32_t   pending;        // orders not answered yet
    uint8_t    app_session;    // PlayGuard holds a session
    uint8_t    foreground;     // and is in the foreground
    uint8_t    configured;     // sync.conf turns the link on and is complete
    uint8_t    read_only;      // the agent refuses writes (see agent_core.h)
    char       version[AGENT_WIRE_VERSION_MAX];   // cut at 23: GetVersion has the whole one
    uint64_t   uptime_ms;
} AgentStatus;

typedef struct {
    uint8_t     valid;
    uint8_t     pad[7];
    SyncRecords records;       // what the agent changed (extra time, console lock, relock)
} AgentRecords;

#ifdef __cplusplus
#define AGENT_SIZE_CHECK(type, size) static_assert(sizeof(type) == (size), #type ": bump AGENT_PROTOCOL")
#else
#define AGENT_SIZE_CHECK(type, size) _Static_assert(sizeof(type) == (size), #type ": bump AGENT_PROTOCOL")
#endif
AGENT_SIZE_CHECK(AgentHello, AGENT_SIZE_HELLO);
AGENT_SIZE_CHECK(AgentHelloReply, AGENT_SIZE_HELLO_REPLY);
AGENT_SIZE_CHECK(AgentOrder, AGENT_SIZE_ORDER);
AGENT_SIZE_CHECK(AgentResult, AGENT_SIZE_RESULT);
AGENT_SIZE_CHECK(AgentStatus, AGENT_SIZE_STATUS);
AGENT_SIZE_CHECK(AgentRecords, AGENT_SIZE_RECORDS);
AGENT_SIZE_CHECK(SyncIntent, AGENT_SIZE_SYNC_INTENT);
AGENT_SIZE_CHECK(SyncStatus, AGENT_SIZE_SYNC_STATUS);
AGENT_SIZE_CHECK(SyncRecords, AGENT_SIZE_SYNC_RECORDS);
AGENT_SIZE_CHECK(AgentAskTime, AGENT_SIZE_ASK_TIME);
AGENT_SIZE_CHECK(AgentTimeRequest, AGENT_SIZE_TIME_REQUEST);
#undef AGENT_SIZE_CHECK

#ifdef __cplusplus
}
#endif
