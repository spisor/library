#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "loopback_port.h"

#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>

typedef SOCKET port_socket;
typedef int address_length;
#define NO_SOCKET INVALID_SOCKET

static int begin_network(void) {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

static void end_network(void) {
    WSACleanup();
}

static void close_socket(port_socket opened) {
    closesocket(opened);
}

static void allow_reuse(port_socket opened) {
    (void)opened;
}

#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

typedef int port_socket;
typedef socklen_t address_length;
#define NO_SOCKET (-1)

static int begin_network(void) {
    return 1;
}

static void end_network(void) {
}

static void close_socket(port_socket opened) {
    close(opened);
}

/** @implNote As Node listens, so a port whose last listener just ended counts as free here where it does there. */
static void allow_reuse(port_socket opened) {
    int on = 1;
    setsockopt(opened, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
}
#endif

#define NEIGHBOURS 20
#define LAST_PORT 65535

/** Listens on port of 127.0.0.1, or on one the system picks for 0, and stops again; the port listened on, 0 for none. */
static int tried_port(int port) {
    struct sockaddr_in address;
    address_length length = sizeof address;
    port_socket opened = socket(AF_INET, SOCK_STREAM, 0);
    if (opened == NO_SOCKET) {
        return 0;
    }
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((unsigned short)port);
    allow_reuse(opened);
    int listened = bind(opened, (struct sockaddr *)&address, sizeof address) == 0 && listen(opened, 1) == 0 &&
                   getsockname(opened, (struct sockaddr *)&address, &length) == 0;
    close_socket(opened);
    return listened ? ntohs(address.sin_port) : 0;
}

int runtime_is_port_free(int port) {
    int is_free = begin_network() && tried_port(port) == port;
    end_network();
    return is_free;
}

int runtime_free_port_after(int port) {
    int found = 0;
    if (begin_network()) {
        for (int step = 1; found == 0 && step <= NEIGHBOURS && port + step <= LAST_PORT; step++) {
            found = tried_port(port + step);
        }
        found = found == 0 ? tried_port(0) : found;
    }
    end_network();
    return found;
}
