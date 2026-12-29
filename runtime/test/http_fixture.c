#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#endif

#include "http_fixture.h"
#include "spisor/allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET fixture_socket;
#define INVALID_FIXTURE_SOCKET INVALID_SOCKET
#define close_socket closesocket
#define SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
typedef int fixture_socket;
#define INVALID_FIXTURE_SOCKET (-1)
#define close_socket close
#define SEND_FLAGS 0
#endif

#include "pause.h"
#include "thread.h"

#define REQUEST_LIMIT 8192
#define HOLD_STEP_MILLISECONDS 10
#define HOLD_LIMIT_MILLISECONDS 10000
#define LOG_LIMIT 65536
#define NO_BODY "Content-Length: 0\r\nConnection: close\r\n\r\n"

/** What a route's answer holds back until the fixture is stopped. */
typedef enum fixture_hold {
    HOLD_NOTHING,
    HOLD_HEAD,
    HOLD_BODY,
    HOLD_BODY_AND_SERVE_ON
} fixture_hold;

struct http_fixture {
    const http_route *routes;
    size_t route_count;
    unsigned served[HTTP_ROUTE_LIMITED_COUNT];
    const char *proxy_refusal;
    unsigned short carried_port;
    fixture_hold hold;
    fixture_socket listener;
    unsigned short port;
    spisor_mutex stopping_lock;
    int stopping;
    char log[LOG_LIMIT];
    size_t log_length;
    fixture_socket silent[HTTP_FIXTURE_SILENT_CONNECTIONS];
    size_t silent_count;
#if defined(_WIN32)
    HANDLE thread;
#else
    pthread_t thread;
#endif
};

static void send_all(fixture_socket connection, const char *bytes, size_t length) {
    size_t sent = 0;
    while (sent < length) {
        int chunk = length - sent > 65536 ? 65536 : (int)(length - sent);
        int wrote = (int)send(connection, bytes + sent, chunk, SEND_FLAGS);
        if (wrote <= 0) {
            return;
        }
        sent += (size_t)wrote;
    }
}

static size_t read_request_head(fixture_socket connection, char *head, size_t capacity) {
    size_t length = 0;
    while (length + 1 < capacity) {
        int received = (int)recv(connection, head + length, (int)(capacity - 1 - length), 0);
        if (received <= 0) {
            break;
        }
        length += (size_t)received;
        head[length] = 0;
        if (strstr(head, "\r\n\r\n") != NULL) {
            break;
        }
    }
    head[length] = 0;
    return length;
}

static void record(http_fixture *fixture, const char *head, size_t length) {
    if (fixture->log_length + length + 1 < LOG_LIMIT) {
        memcpy(fixture->log + fixture->log_length, head, length);
        fixture->log_length += length;
        fixture->log[fixture->log_length] = 0;
    }
}

static int starts_with_ignoring_case(const char *text, const char *prefix) {
    for (; *prefix != 0; text++, prefix++) {
        char left = *text >= 'A' && *text <= 'Z' ? (char)(*text + 32) : *text;
        char right = *prefix >= 'A' && *prefix <= 'Z' ? (char)(*prefix + 32) : *prefix;
        if (left != right) {
            return 0;
        }
    }
    return 1;
}

static int header_equals(const char *head, const char *name, const char *expected) {
    if (expected == NULL) {
        return 0;
    }
    size_t name_length = strlen(name);
    size_t expected_length = strlen(expected);
    for (const char *line = strstr(head, "\r\n"); line != NULL; line = strstr(line + 2, "\r\n")) {
        const char *start = line + 2;
        if (starts_with_ignoring_case(start, name) && start[name_length] == ':') {
            const char *value = start + name_length + 1;
            while (*value == ' ') {
                value++;
            }
            return strncmp(value, expected, expected_length) == 0 && value[expected_length] == '\r';
        }
    }
    return 0;
}

static int is_exhausted(const http_fixture *fixture, size_t index) {
    return index < HTTP_ROUTE_LIMITED_COUNT && fixture->routes[index].answer_limit > 0 &&
           fixture->served[index] >= fixture->routes[index].answer_limit;
}

static const http_route *route_for(http_fixture *fixture, const char *head) {
    const char *path = strchr(head, ' ');
    if (path == NULL) {
        return NULL;
    }
    path++;
    for (size_t index = 0; index < fixture->route_count; index++) {
        size_t length = strlen(fixture->routes[index].path);
        if (strncmp(path, fixture->routes[index].path, length) == 0 && path[length] == ' ' &&
            !is_exhausted(fixture, index)) {
            if (index < HTTP_ROUTE_LIMITED_COUNT) {
                fixture->served[index]++;
            }
            return &fixture->routes[index];
        }
    }
    return NULL;
}

static void answer_not_found(fixture_socket connection) {
    const char *answer = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
    send_all(connection, answer, strlen(answer));
}

/** Holds until stopped, or for HOLD_LIMIT_MILLISECONDS, so a client that never gives up cannot hang its test. */
static int is_stopping(http_fixture *fixture) {
    spisor_mutex_lock(&fixture->stopping_lock);
    int stopping = fixture->stopping;
    spisor_mutex_unlock(&fixture->stopping_lock);
    return stopping;
}

static void hold_until_stopped(http_fixture *fixture) {
    for (long held = 0; !is_stopping(fixture) && held < HOLD_LIMIT_MILLISECONDS; held += HOLD_STEP_MILLISECONDS) {
        runtime_pause_milliseconds(HOLD_STEP_MILLISECONDS);
    }
}

static void answer_route(http_fixture *fixture, fixture_socket connection, const http_route *route,
                         const char *head) {
    char status_line[4096];
    if (header_equals(head, "If-None-Match", route->etag) ||
        header_equals(head, "If-Modified-Since", route->last_modified)) {
        snprintf(status_line, sizeof status_line, "HTTP/1.1 304 Not Modified\r\nConnection: close\r\n\r\n");
        send_all(connection, status_line, strlen(status_line));
        return;
    }
    if (route->stall_milliseconds > 0) {
        runtime_pause_milliseconds(route->stall_milliseconds);
    }
    if (fixture->hold == HOLD_HEAD) {
        hold_until_stopped(fixture);
        return;
    }
    const char *extra = route->extra_headers == NULL ? "" : route->extra_headers;
    int length = snprintf(status_line, sizeof status_line, "HTTP/1.1 %d Fixture\r\nConnection: close\r\n",
                          route->status);
    send_all(connection, status_line, (size_t)length);
    send_all(connection, extra, strlen(extra));
    length = 0;
    if (route->etag != NULL) {
        length += snprintf(status_line + length, sizeof status_line - (size_t)length, "ETag: %s\r\n", route->etag);
    }
    if (route->last_modified != NULL) {
        length += snprintf(status_line + length, sizeof status_line - (size_t)length, "Last-Modified: %s\r\n",
                           route->last_modified);
    }
    if (route->declared_length != HTTP_ROUTE_UNTIL_CLOSE) {
        long long declared = route->declared_length == HTTP_ROUTE_BODY_LENGTH ? (long long)route->body_length
                                                                               : route->declared_length;
        length += snprintf(status_line + length, sizeof status_line - (size_t)length, "Content-Length: %lld\r\n",
                           declared);
    }
    snprintf(status_line + length, sizeof status_line - (size_t)length, "\r\n");
    send_all(connection, status_line, strlen(status_line));
    if (fixture->hold == HOLD_BODY) {
        hold_until_stopped(fixture);
        return;
    }
    if (fixture->hold == HOLD_BODY_AND_SERVE_ON) {
        return;
    }
    send_all(connection, route->body == NULL ? "" : route->body, route->body_length);
}

static fixture_socket connect_to_carried(const http_fixture *fixture) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(fixture->carried_port);
    fixture_socket target = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (target != INVALID_FIXTURE_SOCKET && connect(target, (struct sockaddr *)&address, sizeof address) != 0) {
        close_socket(target);
        target = INVALID_FIXTURE_SOCKET;
    }
    return target;
}

/** Copies one read from one side to the other; 0 once the side read from has closed. */
static int relay_once(fixture_socket from, fixture_socket to) {
    char buffer[16384];
    int received = (int)recv(from, buffer, sizeof buffer, 0);
    if (received <= 0) {
        return 0;
    }
    send_all(to, buffer, (size_t)received);
    return 1;
}

/** Relays both ways until either side closes or the fixture stops. */
static void relay_between(http_fixture *fixture, fixture_socket client, fixture_socket target) {
    int open = 1;
    while (open && !is_stopping(fixture)) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(client, &readable);
        FD_SET(target, &readable);
        struct timeval wait = {0, 200000};
        int highest = (int)(client > target ? client : target);
        int ready = select(highest + 1, &readable, NULL, NULL, &wait);
        if (ready < 0) {
            return;
        }
        if (ready > 0 && FD_ISSET(client, &readable)) {
            open = relay_once(client, target);
        }
        if (open && ready > 0 && FD_ISSET(target, &readable)) {
            open = relay_once(target, client);
        }
    }
}

/**
 * Carries one request to the loopback server: a CONNECT answered 200 and tunnelled, an absolute-form request forwarded
 * with its target in origin form, the rest of its head as it came.
 */
static void carry(http_fixture *fixture, fixture_socket client, const char *head) {
    static const char unreachable[] = "HTTP/1.1 502 Fixture Cannot Reach\r\nContent-Length: 0\r\n\r\n";
    int is_connect = strncmp(head, "CONNECT ", 8) == 0;
    const char *scheme = strstr(head, " http://");
    const char *line_end = strstr(head, "\r\n");
    const char *path = scheme == NULL ? NULL : strchr(scheme + strlen(" http://"), '/');
    if (!is_connect && (path == NULL || line_end == NULL || path > line_end)) {
        send_all(client, unreachable, strlen(unreachable));
        return;
    }
    fixture_socket target = connect_to_carried(fixture);
    if (target == INVALID_FIXTURE_SOCKET) {
        send_all(client, unreachable, strlen(unreachable));
        return;
    }
    if (is_connect) {
        static const char established[] = "HTTP/1.1 200 Connection established\r\n\r\n";
        send_all(client, established, strlen(established));
    } else {
        send_all(target, head, (size_t)(scheme + 1 - head));
        send_all(target, path, strlen(path));
    }
    relay_between(fixture, client, target);
    close_socket(target);
}

static void serve_connection(http_fixture *fixture, fixture_socket connection) {
    char head[REQUEST_LIMIT];
    size_t length = read_request_head(connection, head, sizeof head);
    if (length == 0) {
        return;
    }
    record(fixture, head, length);
    if (fixture->carried_port != 0) {
        carry(fixture, connection, head);
        return;
    }
    if (fixture->proxy_refusal != NULL) {
        send_all(connection, fixture->proxy_refusal, strlen(fixture->proxy_refusal));
        return;
    }
    const http_route *route = route_for(fixture, head);
    if (route == NULL) {
        answer_not_found(connection);
    } else {
        answer_route(fixture, connection, route, head);
    }
}

static void close_connection(fixture_socket connection) {
#if defined(_WIN32)
    shutdown(connection, SD_SEND);
#else
    shutdown(connection, SHUT_WR);
#endif
    close_socket(connection);
}

#if !defined(_WIN32)
/**
 * The connection under a number of FD_SETSIZE or more, or as it was where this process may not have so many. A server
 * is another process: here it leaves the lower numbers, the only ones macOS's libcurl can wait on, to the client.
 */
static fixture_socket out_of_the_clients_way(fixture_socket connection) {
    int moved = fcntl(connection, F_DUPFD_CLOEXEC, FD_SETSIZE);
    if (moved < 0) {
        return connection;
    }
    close_socket(connection);
    return moved;
}
#else
static fixture_socket out_of_the_clients_way(fixture_socket connection) {
    return connection;
}
#endif

static int keep_silent(http_fixture *fixture, fixture_socket connection) {
    if (fixture->hold != HOLD_BODY_AND_SERVE_ON || fixture->silent_count == HTTP_FIXTURE_SILENT_CONNECTIONS) {
        return 0;
    }
    fixture->silent[fixture->silent_count++] = out_of_the_clients_way(connection);
    return 1;
}

static void serve(http_fixture *fixture) {
    while (!is_stopping(fixture)) {
        fixture_socket connection = accept(fixture->listener, NULL, NULL);
        if (connection == INVALID_FIXTURE_SOCKET) {
            continue;
        }
        if (!is_stopping(fixture)) {
            serve_connection(fixture, connection);
        }
        if (!keep_silent(fixture, connection)) {
            close_connection(connection);
        }
    }
    for (size_t index = 0; index < fixture->silent_count; index++) {
        close_connection(fixture->silent[index]);
    }
}

#if defined(_WIN32)
static DWORD WINAPI serving_entry(LPVOID argument) {
    serve(argument);
    return 0;
}
#else
static void *serving_entry(void *argument) {
    serve(argument);
    return NULL;
}
#endif

static int open_listener(http_fixture *fixture) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    fixture->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fixture->listener == INVALID_FIXTURE_SOCKET) {
        return 0;
    }
    socklen_t size = sizeof address;
    if (bind(fixture->listener, (struct sockaddr *)&address, sizeof address) != 0 ||
        listen(fixture->listener, 16) != 0 ||
        getsockname(fixture->listener, (struct sockaddr *)&address, &size) != 0) {
        close_socket(fixture->listener);
        return 0;
    }
    fixture->port = ntohs(address.sin_port);
    return 1;
}

/** @implNote A client that gave up closes its end mid-answer, and macOS has no MSG_NOSIGNAL to stop that write raising SIGPIPE. */
static http_fixture *start(const http_route *routes, size_t count, const char *proxy_refusal,
                           fixture_hold hold, unsigned short carried_port) {
#if defined(_WIN32)
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return NULL;
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    http_fixture *fixture = spisor_memory_allocate_zeroed(1, sizeof *fixture);
    if (fixture == NULL) {
        return NULL;
    }
    fixture->stopping_lock = unlocked;
    fixture->routes = routes;
    fixture->route_count = count;
    fixture->proxy_refusal = proxy_refusal;
    fixture->carried_port = carried_port;
    fixture->hold = hold;
    if (!open_listener(fixture)) {
        spisor_memory_release(fixture);
        return NULL;
    }
#if defined(_WIN32)
    fixture->thread = CreateThread(NULL, 0, serving_entry, fixture, 0, NULL);
    int started = fixture->thread != NULL;
#else
    int started = pthread_create(&fixture->thread, NULL, serving_entry, fixture) == 0;
#endif
    if (!started) {
        close_socket(fixture->listener);
        spisor_memory_release(fixture);
        return NULL;
    }
    return fixture;
}

http_fixture *http_fixture_start(const http_route *routes, size_t count) {
    return start(routes, count, NULL, HOLD_NOTHING, 0);
}

http_fixture *http_fixture_start_holding_head(const http_route *routes, size_t count) {
    return start(routes, count, NULL, HOLD_HEAD, 0);
}

http_fixture *http_fixture_start_holding_body(const http_route *routes, size_t count) {
    return start(routes, count, NULL, HOLD_BODY, 0);
}

http_fixture *http_fixture_start_silent(const http_route *routes, size_t count) {
    return start(routes, count, NULL, HOLD_BODY_AND_SERVE_ON, 0);
}

http_fixture *http_fixture_start_proxy(void) {
    return start(NULL, 0, "HTTP/1.1 502 Fixture Refuses\r\n" NO_BODY, HOLD_NOTHING, 0);
}

http_fixture *http_fixture_start_proxy_wanting_a_sign_in(void) {
    return start(NULL, 0, "HTTP/1.1 407 Fixture Asks\r\nProxy-Authenticate: Basic realm=\"fixture\"\r\n" NO_BODY,
                 HOLD_NOTHING, 0);
}

http_fixture *http_fixture_start_carrying_proxy(unsigned short port) {
    return start(NULL, 0, NULL, HOLD_NOTHING, port);
}

unsigned short http_fixture_port(const http_fixture *fixture) {
    return fixture->port;
}

static void wake_listener(const http_fixture *fixture) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(fixture->port);
    fixture_socket waker = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (waker != INVALID_FIXTURE_SOCKET) {
        connect(waker, (struct sockaddr *)&address, sizeof address);
        close_socket(waker);
    }
}

char *http_fixture_stop(http_fixture *fixture) {
    spisor_mutex_lock(&fixture->stopping_lock);
    fixture->stopping = 1;
    spisor_mutex_unlock(&fixture->stopping_lock);
    wake_listener(fixture);
#if defined(_WIN32)
    WaitForSingleObject(fixture->thread, INFINITE);
    CloseHandle(fixture->thread);
#else
    pthread_join(fixture->thread, NULL);
#endif
    close_socket(fixture->listener);
    char *log = spisor_memory_allocate(fixture->log_length + 1);
    if (log != NULL) {
        memcpy(log, fixture->log, fixture->log_length + 1);
    }
    spisor_memory_release(fixture);
#if defined(_WIN32)
    WSACleanup();
#endif
    return log;
}
