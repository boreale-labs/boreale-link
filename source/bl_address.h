// bl_address — whether an address is one of a local network, or one the whole
// Internet may be between: what a connection without TLS is judged on (Lantern
// SPEC.md § 2.6, the same addresses as lantern-sdk and its
// vectors/server-addresses.json). Local: 10/8, 172.16/12, 192.168/16,
// 100.64/10, fc00::/7, fe80::/10 and loopback; an IPv4 address mapped in IPv6
// is judged as itself. Judged on the address a connection is made to, never on
// a name.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The bytes of an address, 4 (IPv4) or 16 (IPv6). False for another length.
bool bl_address_bytes_local(const uint8_t *addr, size_t len);

// An address as text ("192.168.1.20", "fe80::1%wlan0"): 1 local, 0 not, -1
// when it is not an address (a name: judge what it resolves to).
int bl_address_local(const char *text);

#ifdef __cplusplus
}
#endif
