/**
 * @file
 * One C plugin on both sides of `session.numbers`: with the capability among its manifest's provides it serves it, and
 * with it among its consumes it is a front door as forebay's proxy is, listening on 127.0.0.1 at the port the file
 * `<activations>.port` holds. Each connection sends a number on a line and is answered `<twice it> <the provider's
 * process>`, or `no provider` once no provider serves the capability. A front door that cannot have its port fails its
 * activation.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
/** Apple's headers hide INADDR_LOOPBACK under a strict _POSIX_C_SOURCE otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <process.h>
#include <windows.h>
typedef SOCKET socket_handle;
#define NO_SOCKET INVALID_SOCKET
#define close_socket closesocket
#define process_id() _getpid()
#define PLUGIN_EXPORT __declspec(dllexport)
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <unistd.h>
typedef int socket_handle;
#define NO_SOCKET (-1)
#define close_socket close
#define process_id() getpid()
#define PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

#include <weivel/c/context.h>
#include <weivel/c/host/entry.h>

#include "numbers.h"
#include "thread.h"

#define ACTIVATIONS_VARIABLE "SPISOR_FIXTURE_ACTIVATIONS"
#define CAPABILITY "session.numbers"
#define POLL_MICROSECONDS 50000

typedef struct front_door {
    weivel_c_context *context;
    socket_handle listener;
    runtime_thread thread;
    volatile int stopping;
    int listening;
} front_door;

static front_door door;

static spisor_status double_number(void *context, uint32_t number, uint32_t *doubled, uint32_t *process) {
    (void)context;
    *doubled = number * 2;
    *process = (uint32_t)process_id();
    return SPISOR_OK;
}

static session_numbers_definition numbers = {
    .size = (uint32_t)sizeof numbers,
    .double_number = double_number,
};

static int lists(const weivel_strings *strings, const char *text) {
    for (uint32_t index = 0; index < strings->count; index++) {
        if (strcmp(strings->items[index], text) == 0) {
            return 1;
        }
    }
    return 0;
}

static unsigned short port_of(const char *activations) {
    char path[2048];
    unsigned port = 0;
    snprintf(path, sizeof path, "%s.port", activations == NULL ? "" : activations);
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        if (fscanf(file, "%u", &port) != 1) {
            port = 0;
        }
        fclose(file);
    }
    return (unsigned short)port;
}

/** Answers number through the first provider the layer resolves, into text. */
static void answer(weivel_c_context *context, uint32_t number, char *text, size_t capacity) {
    weivel_c_implementations found = WEIVEL_INIT(weivel_c_implementations);
    uint32_t doubled = 0;
    uint32_t process = 0;
    snprintf(text, capacity, "no provider\n");
    if (weivel_c_context_all_capabilities(context, CAPABILITY, &found, NULL) == WEIVEL_C_STATUS_OK && found.count > 0) {
        const session_numbers_definition *provider = found.items[0];
        if (provider->double_number(provider->context, number, &doubled, &process) == SPISOR_OK) {
            snprintf(text, capacity, "%u %u\n", (unsigned)doubled, (unsigned)process);
        }
    }
    weivel_c_implementations_release(&found);
}

static int is_waiting(socket_handle handle) {
    fd_set reading;
    struct timeval wait = {0, POLL_MICROSECONDS};
    FD_ZERO(&reading);
    FD_SET(handle, &reading);
    return select((int)handle + 1, &reading, NULL, NULL, &wait) > 0;
}

static void serve_one(front_door *self, socket_handle client) {
    char asked[32] = "";
    char text[64];
    if (recv(client, asked, sizeof asked - 1, 0) > 0) {
        answer(self->context, (uint32_t)strtoul(asked, NULL, 10), text, sizeof text);
        send(client, text, (int)strlen(text), 0);
    }
}

static void serve(void *argument) {
    front_door *self = argument;
    while (!self->stopping) {
        if (is_waiting(self->listener)) {
            socket_handle client = accept(self->listener, NULL, NULL);
            if (client != NO_SOCKET) {
                serve_one(self, client);
                close_socket(client);
            }
        }
    }
}

/**
 * Listens at port, as Node's server does.
 *
 * @implNote SO_REUSEADDR on POSIX alone, where it only passes a closed connection's wait; on Windows it would let two
 * front doors hold one port.
 */
static socket_handle listen_at(unsigned short port) {
    struct sockaddr_in address;
    socket_handle listener = socket(AF_INET, SOCK_STREAM, 0);
#if !defined(_WIN32)
    int reused = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reused, sizeof reused);
#endif
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (listener != NO_SOCKET &&
        (bind(listener, (struct sockaddr *)&address, sizeof address) != 0 || listen(listener, 16) != 0)) {
        close_socket(listener);
        listener = NO_SOCKET;
    }
    return listener;
}

static int opens_front_door(weivel_c_context *context) {
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    door.context = context;
    door.stopping = 0;
    door.listener = listen_at(port_of(getenv(ACTIVATIONS_VARIABLE)));
    door.listening = door.listener != NO_SOCKET && runtime_thread_start(&door.thread, serve, &door);
    return door.listening;
}

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    const weivel_manifest *manifest = NULL;
    (void)data;
    (void)completion;
    if (weivel_c_context_manifest(context, &manifest) != WEIVEL_C_STATUS_OK || manifest == NULL) {
        *reason = "the plugin's manifest cannot be read from its context";
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (lists(&manifest->capabilities.provides, CAPABILITY) &&
        weivel_c_context_provide_capability(context, CAPABILITY, &numbers, NULL, NULL) != WEIVEL_C_STATUS_OK) {
        *reason = CAPABILITY " could not be provided";
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (lists(&manifest->capabilities.consumes, CAPABILITY) && !opens_front_door(context)) {
        *reason = "the front door's port is taken";
        return WEIVEL_C_ENTRY_FAILED;
    }
    return WEIVEL_C_ENTRY_DONE;
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)completion;
    (void)reason;
    if (door.listening && door.context == context) {
        door.stopping = 1;
        runtime_thread_join(&door.thread);
        close_socket(door.listener);
        door.listening = 0;
    }
    return WEIVEL_C_ENTRY_DONE;
}

PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    entry->data = NULL;
    return WEIVEL_C_STATUS_OK;
}
