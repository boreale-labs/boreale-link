// bl_net — the plain TCP stream under the MQTT client (POSIX sockets: libnx
// on the Switch, the host's on desktop), and a monotonic clock. The socket
// service itself must already be up (an app's framework starts it; a
// sysmodule calls socketInitialize).
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include "mqtt_client.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int fd;
} BlTcp;

// A BlIo over `tcp` (which must outlive it).
BlIo bl_tcp_io(BlTcp *tcp);

// The broker or server `io` is connected to: 1 an address of a local network
// (bl_address.h), 0 another one (or one that cannot be read), -1 when `io` is
// not a bl_tcp_io.
int bl_net_io_local(const BlIo *io);

// What `host` resolves to, for what a screen says before a connection is made:
// 1 local addresses only, 0 another one among them, -1 when it cannot be
// resolved. It blocks as long as the resolver does.
int bl_net_host_local(const char *host);

// Milliseconds from an arbitrary start, never going back.
uint64_t bl_now_ms(void);

#ifdef __cplusplus
}
#endif
