// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "bl_address.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>

static bool v4_local(const uint8_t *a)
{
    return a[0] == 10 || a[0] == 127 || (a[0] == 172 && a[1] >= 16 && a[1] <= 31) || (a[0] == 192 && a[1] == 168) ||
           (a[0] == 100 && a[1] >= 64 && a[1] <= 127);
}

bool bl_address_bytes_local(const uint8_t *a, size_t len)
{
    if (len == 4) return v4_local(a);
    if (len != 16) return false;
    static const uint8_t MAPPED[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    static const uint8_t LOOPBACK[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };
    if (!memcmp(a, MAPPED, sizeof(MAPPED))) return v4_local(a + 12);
    return (a[0] & 0xfe) == 0xfc || (a[0] == 0xfe && (a[1] & 0xc0) == 0x80) || !memcmp(a, LOOPBACK, sizeof(LOOPBACK));
}

int bl_address_local(const char *text)
{
    if (!text) return -1;
    uint8_t bytes[16];
    if (inet_pton(AF_INET, text, bytes) == 1) return bl_address_bytes_local(bytes, 4);
    // A zone says which interface, not which address.
    char bare[64];
    const size_t n = strcspn(text, "%");
    if (n >= sizeof(bare)) return -1;
    memcpy(bare, text, n);
    bare[n] = '\0';
    if (inet_pton(AF_INET6, bare, bytes) == 1) return bl_address_bytes_local(bytes, 16);
    return -1;
}
