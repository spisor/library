#ifndef RUNTIME_TEST_HELD_PORT_H
#define RUNTIME_TEST_HELD_PORT_H

#include <string.h>

/**
 * @file
 * A port of 127.0.0.1 a test listens on, as another program would.
 * A test including it defines _DARWIN_C_SOURCE on Apple first.
 */

#if defined(_WIN32)
#include <winsock2.h>

typedef SOCKET held_port;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int held_port;
#endif

#include "check.h"

static inline held_port hold_port(int port) {
    struct sockaddr_in address;
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    held_port held = socket(AF_INET, SOCK_STREAM, 0);
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((unsigned short)port);
    CHECK(bind(held, (struct sockaddr *)&address, sizeof address) == 0 && listen(held, 1) == 0);
    return held;
}

static inline void release_port(held_port held) {
#if defined(_WIN32)
    closesocket(held);
    WSACleanup();
#else
    close(held);
#endif
}

#endif
