/**
 * @file
 * One C plugin on both sides of `session.numbers`: with the capability among its manifest's provides it serves it, and
 * with it among its consumes it is a front door as forebay's proxy is, listening on 127.0.0.1 at the port the file
 * `<activations>.port` holds. Each connection sends `<number> [own|other]` on a line, for any provider, one beside the
 * front door or one in another process, and is answered `<twice it> <the provider's process>`, `failed <status>` when
 * the call did, or `no provider`; `<number> told` is answered `<provider> <state>` for each the session was to run, or
 * `untold`, and `<number> begun` so for the front door itself, which provides `session.inner`. A number from 1000 on
 * takes as many milliseconds to double. Connections are answered beside each other, and a front door that is
 * deactivated finishes those it began; `<activations>.answering` is there while any is. One that cannot have its port
 * fails its activation.
 *
 * Either adds a character to `<activations>.<plugin id>.count` as it starts, takes the milliseconds
 * `<activations>.<plugin id>.slow` holds to start, ends its process before it is ready when `<activations>.<plugin
 * id>.die` is there, and the milliseconds `<activations>.<plugin id>.crash` holds after it started. Where
 * `<activations>.<plugin id>.leave` is there it writes `<activations>.<plugin id>.leaving`, takes the milliseconds that
 * holds to end, and only then writes `<activations>.<plugin id>.left`, as one that saves its last state. While its library is
 * loaded it hangs for the milliseconds `<activations>.<plugin id>.load` holds, its id read from the folder it was
 * installed in, its process and its start then noted in `<activations>.<plugin id>.processes`, as for one that starts
 * slowly. On Linux nobody else is told what its process has open when `<activations>.<plugin id>.hidden` is there.
 */

#if defined(__linux__)
/** dladdr. */
#define _GNU_SOURCE
#endif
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
#include <dlfcn.h>
#include <sys/resource.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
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
#include "runtime/session.h"
#include "process_alive.h"
#include "quiet_send.h"
#include "pause.h"
#include "thread.h"

#define ACTIVATIONS_VARIABLE "SPISOR_FIXTURE_ACTIVATIONS"
#define CAPABILITY "session.numbers"
/** What a front door provides to the plugins beside it alone. */
#define INNER_CAPABILITY "session.inner"
/** What a provider in one layer needs of another in a third. */
#define DEEP_CAPABILITY "session.deep"
#define POLL_MICROSECONDS 50000
#define LEAST_SLOW_NUMBER 1000
#define MOST_CONNECTIONS 64
#define CRASHED_EXIT_CODE 3
#define NO_NUMBER (-1)

typedef struct front_door front_door;

/** One connection being answered on a thread of its own. */
typedef struct served_connection {
    front_door *door;
    socket_handle client;
    runtime_thread thread;
    int started;
    int finished;
} served_connection;

struct front_door {
    weivel_c_context *context;
    socket_handle listener;
    runtime_thread thread;
    int stopping;
    int listening;
    served_connection connections[MOST_CONNECTIONS];
};

static front_door door;
static spisor_mutex flags = SPISOR_MUTEX_INIT;

/** Raises a flag another thread asks for. */
static void raise_flag(int *flag) {
    spisor_mutex_lock(&flags);
    *flag = 1;
    spisor_mutex_unlock(&flags);
}

static int is_raised(const int *flag) {
    spisor_mutex_lock(&flags);
    int raised = *flag;
    spisor_mutex_unlock(&flags);
    return raised;
}

static spisor_status double_number(void *context, uint32_t number, uint32_t *doubled, uint32_t *process) {
    (void)context;
    runtime_pause_milliseconds(number < LEAST_SLOW_NUMBER ? 0 : (long)number);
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

static FILE *open_beside_activations(const char *name, const char *mode) {
    const char *activations = getenv(ACTIVATIONS_VARIABLE);
    char path[2048];
    snprintf(path, sizeof path, "%s.%s", activations == NULL ? "" : activations, name);
    return fopen(path, mode);
}

static void remove_beside_activations(const char *name) {
    const char *activations = getenv(ACTIVATIONS_VARIABLE);
    char path[2048];
    snprintf(path, sizeof path, "%s.%s", activations == NULL ? "" : activations, name);
    remove(path);
}

/** The number the file of name beside the activations holds, NO_NUMBER without one. */
static long number_in(const char *name) {
    long number = NO_NUMBER;
    FILE *file = open_beside_activations(name, "rb");
    if (file != NULL) {
        number = fscanf(file, "%ld", &number) == 1 ? number : NO_NUMBER;
        fclose(file);
    }
    return number;
}

static long number_of(const char *plugin, const char *kind) {
    char name[256];
    snprintf(name, sizeof name, "%s.%s", plugin, kind);
    return number_in(name);
}

/** Whether provider is where asked for, NULL for anywhere; one that cannot say is taken to be elsewhere. */
static int is_asked_for(const session_numbers_definition *provider, const char *where) {
    uint32_t doubled = 0;
    uint32_t process = 0;
    int own = provider->double_number(provider->context, 0, &doubled, &process) == SPISOR_OK &&
              process == (uint32_t)process_id();
    return where == NULL || own == (strcmp(where, "own") == 0);
}

/** Answers number through the first provider where asked for, into text. */
static void answer(weivel_c_context *context, uint32_t number, const char *where, char *text, size_t capacity) {
    weivel_c_implementations found = WEIVEL_INIT(weivel_c_implementations);
    uint32_t doubled = 0;
    uint32_t process = 0;
    int answered = 0;
    snprintf(text, capacity, "no provider\n");
    (void)weivel_c_context_all_capabilities(context, CAPABILITY, &found, NULL);
    for (uint32_t index = 0; !answered && index < found.count; index++) {
        const session_numbers_definition *provider = found.items[index];
        if (is_asked_for(provider, where)) {
            spisor_status status = provider->double_number(provider->context, number, &doubled, &process);
            answered = status == SPISOR_OK;
            snprintf(text, capacity, answered ? "%u %u\n" : "failed %u\n", answered ? (unsigned)doubled : (unsigned)status,
                     (unsigned)process);
        }
    }
    weivel_c_implementations_release(&found);
}

/** Answers how each provider of capability the session was to run stands, as the scope's session tells, into text. */
static void tell(weivel_c_context *context, const char *capability, char *text, size_t capacity) {
    void *service = NULL;
    runtime_session_question question = WEIVEL_INIT(runtime_session_question);
    runtime_session_plugins told = WEIVEL_INIT(runtime_session_plugins);
    question.service = capability;
    const runtime_session *session =
        weivel_c_context_get_service(context, RUNTIME_SESSION_SERVICE, &service, NULL) == WEIVEL_C_STATUS_OK ? service : NULL;
    int answered = session != NULL && session->providers_of(session->context, &question, &told, NULL) == SPISOR_OK;
    size_t length = (size_t)snprintf(text, capacity, "%s", answered ? "" : "untold");
    for (size_t index = 0; answered && index < told.plugin_count && length < capacity; index++) {
        length += (size_t)snprintf(text + length, capacity - length, "%s %u ", told.plugins[index].id,
                                   (unsigned)told.plugins[index].state);
    }
    if (answered) {
        session->release_plugins(session->context, &told);
    }
    snprintf(text + (length < capacity - 2 ? length : capacity - 2), 2, "\n");
}

static int is_waiting(socket_handle handle) {
    fd_set reading;
    struct timeval wait = {0, POLL_MICROSECONDS};
    FD_ZERO(&reading);
    FD_SET(handle, &reading);
    return select((int)handle + 1, &reading, NULL, NULL, &wait) > 0;
}

/** Counts change more connections being answered, the file beside the activations there while there is any. */
static void count_answering(int change) {
    static spisor_mutex lock = SPISOR_MUTEX_INIT;
    static int answering;
    spisor_mutex_lock(&lock);
    answering += change;
    if (answering == 0) {
        remove_beside_activations("answering");
    } else if (answering == change) {
        FILE *file = open_beside_activations("answering", "wb");
        if (file != NULL) {
            fclose(file);
        }
    }
    spisor_mutex_unlock(&lock);
}

static void serve_one(void *argument) {
    served_connection *served = argument;
    char asked[32] = "";
    char where[16] = "";
    char text[256];
    unsigned number = 0;
    count_answering(1);
    if (recv(served->client, asked, sizeof asked - 1, 0) > 0 && sscanf(asked, "%u %15s", &number, where) > 0) {
        if (strcmp(where, "told") == 0) {
            tell(served->door->context, CAPABILITY, text, sizeof text);
        } else if (strcmp(where, "begun") == 0) {
            tell(served->door->context, INNER_CAPABILITY, text, sizeof text);
        } else {
            answer(served->door->context, number, where[0] == 0 ? NULL : where, text, sizeof text);
        }
        send_quietly(served->client, text, (int)strlen(text));
    }
    close_socket(served->client);
    count_answering(-1);
    raise_flag(&served->finished);
}

static void finish_connection(served_connection *served) {
    if (served->started) {
        runtime_thread_join(&served->thread);
        served->started = 0;
    }
}

/** Answers client on a thread of its own, or hangs up when as many as fit are being answered. */
static void take_connection(front_door *self, socket_handle client) {
    for (size_t index = 0; index < MOST_CONNECTIONS; index++) {
        served_connection *served = &self->connections[index];
        if (served->started && is_raised(&served->finished)) {
            finish_connection(served);
        }
        if (!served->started) {
            served->door = self;
            served->client = client;
            served->finished = 0;
            served->started = runtime_thread_start(&served->thread, serve_one, served);
            if (served->started) {
                return;
            }
        }
    }
    close_socket(client);
}

static void serve(void *argument) {
    front_door *self = argument;
    while (!is_raised(&self->stopping)) {
        if (is_waiting(self->listener)) {
            socket_handle client = accept(self->listener, NULL, NULL);
            if (client != NO_SOCKET) {
                take_connection(self, client);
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

/** Asks for the secret of the session, as a front door that lets in only who has it does; refused for any other. */
static void ask_for_entry(weivel_c_context *context) {
    void *service = NULL;
    runtime_session_entry entry = WEIVEL_INIT(runtime_session_entry);
    if (weivel_c_context_get_service(context, RUNTIME_SESSION_SERVICE, &service, NULL) == WEIVEL_C_STATUS_OK) {
        const runtime_session *session = service;
        if (session->entry(session->context, &entry, NULL) == SPISOR_OK) {
            session->release_entry(session->context, &entry);
        }
    }
}

static int opens_front_door(weivel_c_context *context) {
#if defined(_WIN32)
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
#endif
    ask_for_entry(context);
    door.context = context;
    door.stopping = 0;
    door.listener = listen_at((unsigned short)number_in("port"));
    door.listening = door.listener != NO_SOCKET && runtime_thread_start(&door.thread, serve, &door);
    return door.listening;
}

static void crash(void *argument) {
    runtime_pause_milliseconds(*(const long *)argument);
    _exit(CRASHED_EXIT_CODE);
}

static void note_start(const char *plugin) {
    char name[256];
    snprintf(name, sizeof name, "%s.count", plugin);
    FILE *file = open_beside_activations(name, "ab");
    if (file != NULL) {
        fputc('x', file);
        fclose(file);
    }
}

static void note_process(const char *plugin) {
    char name[256];
    snprintf(name, sizeof name, "%s.processes", plugin);
    FILE *file = open_beside_activations(name, "ab");
    if (file != NULL) {
        fprintf(file, "%ld %.17g\n", (long)process_id(), runtime_process_start((double)process_id()));
        fclose(file);
    }
}

/** Hangs as the file beside the activations says, for the plugin whose library stands at path. */
static void hang_in_load(const char *path) {
    char plugin[128] = "";
    const char *installed = strstr(path, "bundles");
    if (installed == NULL || sscanf(installed, "bundles%*[/\\]%127[^/\\]", plugin) != 1) {
        return;
    }
    long milliseconds = number_of(plugin, "load");
    if (milliseconds != NO_NUMBER) {
        note_process(plugin);
        runtime_pause_milliseconds(milliseconds);
    }
}

#if defined(_WIN32)

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved) {
    char path[2048];
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH && GetModuleFileNameA(module, path, sizeof path) != 0) {
        hang_in_load(path);
    }
    return TRUE;
}

#else

__attribute__((constructor)) static void loaded(void) {
    static const char of_this_library = 0;
    Dl_info found;
    if (dladdr(&of_this_library, &found) != 0) {
        hang_in_load(found.dli_fname);
    }
}

#endif

/** Starts as the files beside the activations have plugin start: slowly, or to end its process a while after. */
static void misbehave(const char *plugin) {
    static long crashes_after;
    static runtime_thread crashing;
    note_start(plugin);
    if (number_of(plugin, "slow") != NO_NUMBER) {
        note_process(plugin);
        runtime_pause_milliseconds(number_of(plugin, "slow"));
    }
    if (number_of(plugin, "die") != NO_NUMBER) {
        _exit(CRASHED_EXIT_CODE);
    }
    crashes_after = number_of(plugin, "crash");
    if (crashes_after != NO_NUMBER) {
        runtime_thread_start(&crashing, crash, &crashes_after);
    }
}

static void hide(const char *plugin) {
#if defined(__linux__)
    if (number_of(plugin, "hidden") != NO_NUMBER) {
        prctl(PR_SET_DUMPABLE, 0);
    }
#else
    (void)plugin;
#endif
}

/** Lets this process start threads or none, as on a system that has none left. */
static void allow_threads(int allowed) {
#if !defined(_WIN32)
    struct rlimit limit;
    if (getrlimit(RLIMIT_NPROC, &limit) == 0) {
        limit.rlim_cur = allowed ? limit.rlim_max : 0;
        setrlimit(RLIMIT_NPROC, &limit);
    }
#else
    (void)allowed;
#endif
}

/** Denies this process threads for as long as the file of plugin is there, first after what it holds. */
static void starve_as_told(void *plugin) {
    long after = number_of(plugin, "starve");
    runtime_pause_milliseconds(after == NO_NUMBER ? 0 : after);
    for (;;) {
        allow_threads(number_of(plugin, "starve") == NO_NUMBER);
        runtime_pause_milliseconds(20);
    }
}

/** Denies this process threads when the file says so: at once and for good for 0, else as starve_as_told does. */
static void starve(const char *plugin) {
    static char starved[128];
    static runtime_thread starving;
    long after = number_of(plugin, "starve");
    if (after == 0) {
        allow_threads(0);
    } else if (after != NO_NUMBER) {
        snprintf(starved, sizeof starved, "%s", plugin);
        runtime_thread_start(&starving, starve_as_told, starved);
    }
}

/** Provides capability when manifest lists it; 0 when it could not be. */
static int provides_as_listed(weivel_c_context *context, const weivel_manifest *manifest, const char *capability) {
    return !lists(&manifest->capabilities.provides, capability) ||
           weivel_c_context_provide_capability(context, capability, &numbers, NULL, NULL) == WEIVEL_C_STATUS_OK;
}

/** Of the plugin this process activated, for what is told of it as it ends. */
static char own_name[128];

static uint32_t activate(void *data, weivel_c_context *context, weivel_c_completion *completion, const char **reason) {
    const weivel_manifest *manifest = NULL;
    (void)data;
    (void)completion;
    if (weivel_c_context_manifest(context, &manifest) != WEIVEL_C_STATUS_OK || manifest == NULL) {
        *reason = "the plugin's manifest cannot be read from its context";
        return WEIVEL_C_ENTRY_FAILED;
    }
    misbehave(manifest->import_name);
    if (!provides_as_listed(context, manifest, CAPABILITY) || !provides_as_listed(context, manifest, INNER_CAPABILITY) ||
        !provides_as_listed(context, manifest, DEEP_CAPABILITY)) {
        *reason = "a capability its manifest lists could not be provided";
        return WEIVEL_C_ENTRY_FAILED;
    }
    if (lists(&manifest->capabilities.consumes, CAPABILITY) && !lists(&manifest->capabilities.provides, CAPABILITY) &&
        !opens_front_door(context)) {
        *reason = "the front door's port is taken";
        return WEIVEL_C_ENTRY_FAILED;
    }
    starve(manifest->import_name);
    snprintf(own_name, sizeof own_name, "%s", manifest->import_name);
    hide(manifest->import_name);
    return WEIVEL_C_ENTRY_DONE;
}

static void save_as(const char *kind) {
    char name[256];
    snprintf(name, sizeof name, "%s.%s", own_name, kind);
    FILE *file = open_beside_activations(name, "wb");
    if (file != NULL) {
        fputs("saved", file);
        fclose(file);
    }
}

static void leave_as_told(void) {
    long milliseconds = number_of(own_name, "leave");
    if (milliseconds == NO_NUMBER) {
        return;
    }
    save_as("leaving");
    runtime_pause_milliseconds(milliseconds);
    save_as("left");
}

static uint32_t deactivate(void *data, weivel_c_context *context, weivel_c_completion *completion,
                           const char **reason) {
    (void)data;
    (void)completion;
    (void)reason;
    if (door.listening && door.context == context) {
        raise_flag(&door.stopping);
        runtime_thread_join(&door.thread);
        close_socket(door.listener);
        for (size_t index = 0; index < MOST_CONNECTIONS; index++) {
            finish_connection(&door.connections[index]);
        }
        door.listening = 0;
    }
    leave_as_told();
    return WEIVEL_C_ENTRY_DONE;
}

PLUGIN_EXPORT weivel_c_status weivel_c_plugin_entry(weivel_c_entry *entry) {
    entry->activate = activate;
    entry->deactivate = deactivate;
    entry->data = NULL;
    return WEIVEL_C_STATUS_OK;
}
