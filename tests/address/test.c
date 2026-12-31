// Host tests for bl_address and what bl_net says of a connection or a name:
// the addresses of the specification's vectors/server-addresses.json, and a
// real loopback connection.
// Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
#include "check.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "bl_address.h"
#include "bl_net.h"

static void test_text(void)
{
    static const struct { const char *address; int local; } CASES[] = {
        { "192.168.1.20", 1 }, { "10.0.0.7", 1 }, { "172.16.0.1", 1 }, { "172.31.255.254", 1 }, { "172.32.0.1", 0 },
        { "100.64.0.1", 1 }, { "100.127.255.254", 1 }, { "100.128.0.1", 0 }, { "127.0.0.1", 1 }, { "::1", 1 },
        { "fd12:3456:789a::1", 1 }, { "fe80::1%wlan0", 1 }, { "::ffff:192.168.1.20", 1 }, { "::ffff:203.0.113.9", 0 },
        { "169.254.12.34", 0 }, { "203.0.113.9", 0 }, { "2001:db8::1", 0 }, { "0.0.0.0", 0 }, { "::", 0 },
        { "224.0.0.251", 0 }, { "255.255.255.255", 0 }, { "shelf.local", -1 }, { "", -1 },
    };
    for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
        if (!CHECK(bl_address_local(CASES[i].address) == CASES[i].local))
            fprintf(stderr, "  %s\n", CASES[i].address);
    }
    CHECK(bl_address_local(NULL) == -1);
}

static void test_connection(void)
{
    const int server = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    REQUIRE(server >= 0 && !bind(server, (struct sockaddr *)&a, sizeof(a)) && !listen(server, 1) &&
            !getsockname(server, (struct sockaddr *)&a, &len));
    BlTcp tcp = { .fd = -1 };
    const BlIo io = bl_tcp_io(&tcp);
    CHECK(bl_net_io_local(&io) == 0);   // not connected: nothing says it is local
    char err[128] = "";
    CHECK(io.open(io.ctx, "127.0.0.1", ntohs(a.sin_port), 2000, err, sizeof(err)) == 0);
    CHECK(bl_net_io_local(&io) == 1);
    io.close(io.ctx);
    close(server);
    const BlIo other = { 0 };
    CHECK(bl_net_io_local(&other) == -1);
    CHECK(bl_net_host_local("127.0.0.1") == 1 && bl_net_host_local("203.0.113.9") == 0 && bl_net_host_local("") == -1);
}

int main(void)
{
    test_text();
    test_connection();
    return CHECK_DONE("address: all tests passed");
}
