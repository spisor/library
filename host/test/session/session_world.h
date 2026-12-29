#ifndef HOST_TEST_SESSION_WORLD_H
#define HOST_TEST_SESSION_WORLD_H

/**
 * @file
 * A world whose loader runs a front door in one layer and a provider it calls in another, both numbers_plugin.c, and the
 * windows spisor-host launch opens in it. Included before any other header.
 */

#if defined(_WIN32)
#include <winsock2.h>
#else
/** Apple's headers hide INADDR_LOOPBACK under the _POSIX_C_SOURCE the install fixture asks for otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include "c_plugin_fixture.h"

#if defined(_WIN32)
typedef SOCKET socket_handle;
#define NO_SOCKET INVALID_SOCKET
#define close_socket closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
typedef int socket_handle;
#define NO_SOCKET (-1)
#define close_socket close
#endif

#include "cache_folders.h"
#include "holders.h"
#include "holders_lock.h"
#include "manifest_fixture.h"
#include "quiet_send.h"
#include "record_head.h"
#include "runtime/session.h"

#define CONSUMER "numbers-consumer"
/** A provider beside the front door, so the one in the other layer is not all its consumer has. */
#define OWN_PROVIDER "numbers-own"
#define PROVIDER "numbers-provider"
#define SECOND_LANGUAGE "fixture-two"
/** The plugins of a loader whose front door runs beside its provider, and of one where a layer of its own has that. */
#define ONE_LAYER "[\"" CONSUMER "\", \"" OWN_PROVIDER "\"]"
#define TWO_LAYERS "[\"" CONSUMER "\", \"" PROVIDER "\"]"
#define PROVIDES_NUMBERS "{\"provides\": [\"session.numbers\"]}"
#define PROVIDER_IDENTITY LOADER_ID "." SECOND_LANGUAGE
/** The one library id, beside runtime, an install names in a language host's boot hint. */
#define HINTED_LIBRARY "forebay-library"
/** How long a window whose layer died may take to be answered again, and a session to end once unheld. */
#define REPAIR_MILLISECONDS 15000
#define END_MILLISECONDS (3 * 5000 + STOP_ALLOWANCE)
/** The 10 seconds a layer that leaves has until it ends itself, and what that takes on a busy machine. */
#define UNWATCHED_MILLISECONDS 15000

/** One launch of the loader and the tag of its application. */
typedef struct window {
    program launcher;
    char tag[32];
    double started_after;
    int answered;
} window;

static unsigned short front_door_port;
/** The `hurry` of every world installed from now on, NULL for the waits as they are shipped. */
static const char *session_hurry;

static inline struct sockaddr_in loopback(unsigned short port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

/** A port nothing listens at now, which the world's front door takes. */
static inline unsigned short free_port(void) {
    struct sockaddr_in address = loopback(0);
    socket_handle probe = socket(AF_INET, SOCK_STREAM, 0);
#if defined(_WIN32)
    int length = sizeof address;
#else
    socklen_t length = sizeof address;
#endif
    CHECK(bind(probe, (struct sockaddr *)&address, sizeof address) == 0);
    CHECK(getsockname(probe, (struct sockaddr *)&address, &length) == 0);
    close_socket(probe);
    return ntohs(address.sin_port);
}

/** client, connected to the front door with asked sent over it; closed and NO_SOCKET when the door is not reached. */
static inline socket_handle asks_over(socket_handle client, const char *asked) {
    struct sockaddr_in address = loopback(front_door_port);
    int length = (int)strlen(asked);
    if (connect(client, (struct sockaddr *)&address, sizeof address) != 0 || !send_quietly(client, asked, length)) {
        close_socket(client);
        return NO_SOCKET;
    }
    return client;
}

/** A connection to the front door over which asked was sent, NO_SOCKET when it is not reached. */
static inline socket_handle asks(const char *asked) {
    return asks_over(socket(AF_INET, SOCK_STREAM, 0), asked);
}

/** What the front door answers over client, awaited, client then closed: 1 with it in text, 0 for nothing. */
static inline int hears(socket_handle client, char *text, size_t capacity) {
    int received = 0;
    memset(text, 0, capacity);
    if (client != NO_SOCKET) {
        received = (int)recv(client, text, (int)capacity - 1, 0);
        close_socket(client);
    }
    return received > 0;
}

/** Asks the front door to double 21, as an application would: 1 with its answer in text, 0 when it is not reached. */
static inline int is_answered(char *text, size_t capacity) {
    return hears(asks("21\n"), text, capacity);
}

/** Whether what client asked is answered with a number by a process, whose id is then in *process. */
static inline int hears_doubled(socket_handle client, long *process) {
    char text[64];
    unsigned doubled = 0;
    unsigned answered_by = 0;
    int answered = hears(client, text, sizeof text) && sscanf(text, "%u %u", &doubled, &answered_by) == 2;
    *process = answered ? (long)answered_by : 0;
    return answered;
}

/** Whether asked is answered with a number by a process, whose id is then in *process. */
static inline int is_doubled(const char *asked, long *process) {
    return hears_doubled(asks(asked), process);
}

static inline int reaches_the_provider(long *process) {
    return is_doubled("21\n", process);
}

static inline long layer_pid(const host_world *world, const char *identity) {
    cJSON *holders = holders_of(world, identity);
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(holders, "pid");
    long found = cJSON_IsNumber(pid) ? (long)pid->valuedouble : 0;
    cJSON_Delete(holders);
    meet_process(found);
    return found;
}

/** The numbers plugin as version of id in language, its manifest's capabilities the JSON object given. */
static inline void list_numbers_plugin(host_world *world, const char *id, const char *version, const char *language,
                                       const char *capabilities) {
    char manifest[2048];
    char rest[128];
    snprintf(manifest, sizeof manifest,
             "{\"id\": \"%s\", \"importName\": \"%s\", \"version\": \"%s\", \"language\": \"%s\", "
             "\"entry\": \"%s\", \"capabilities\": %s, \"services\": {\"consumes\": [\"" RUNTIME_SESSION_SERVICE "\"]}}",
             id, id, version, language, file_name_of(NUMBERS_PLUGIN_PATH), capabilities);
    snprintf(rest, sizeof rest, "inputs/%s", id);
    char *folder = runtime_joined(world->base.root, rest);
    char *path = runtime_joined(folder, "plugin.json");
    write_manifest_in(folder, manifest);
    list_built_plugin(world, path, NUMBERS_PLUGIN_PATH);
    spisor_memory_release(path);
    spisor_memory_release(folder);
}

static inline void list_numbers_library(install_base *base) {
    cJSON *item = catalog_item(base, HINTED_LIBRARY, "library", NULL, "1.0.0");
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", "library.json", NUMBERS_DECLARATION_PATH);
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", file_name_of(NUMBERS_LIBRARY_PATH), NUMBERS_LIBRARY_PATH);
}

/** Installs the loader requiring plugins, a JSON array of ids, every plugin of the world listed in the catalog. */
static inline void install_session_world_requiring(host_world *world, const char *label, const char *plugins) {
    char port[32];
    start_world_at(world, "life", label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    world->hurry = session_hurry;
    char *runtime_folder = runtime_joined(session_hurry == NULL ? STAGED_BUNDLES_PATH : HURRIED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, runtime_folder);
    spisor_memory_release(runtime_folder);
    list_numbers_library(base);
    list_loader_requiring(base, LOADER_ID, "1.0.0",
                          application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"), "[]", 0, "[]", plugins);
    list_numbers_plugin(world, CONSUMER, "1.0.0", "c", "{\"consumes\": [\"session.numbers\"]}");
    list_numbers_plugin(world, OWN_PROVIDER, "1.0.0", "c", PROVIDES_NUMBERS);
    list_numbers_plugin(world, PROVIDER, "1.0.0", SECOND_LANGUAGE, PROVIDES_NUMBERS);
    list_staged_c_host(base);
    list_c_host_program_as(world, SECOND_LANGUAGE);
    write_catalog(base);
    front_door_port = free_port();
    snprintf(port, sizeof port, "%u", (unsigned)front_door_port);
    write_in(base->root, "activations.txt.port", port);
    CHECK(world_install(world, NULL, world->bin) == 0);
}

static inline void install_session_world(host_world *world, const char *label) {
    install_session_world_requiring(world, label, TWO_LAYERS);
}

static inline void start_window(host_world *world, window *opened, const char *tag) {
    const char *passed[] = {opened->tag, "0", NULL};
    memset(opened, 0, sizeof *opened);
    snprintf(opened->tag, sizeof opened->tag, "%s", tag);
    launch(world, &opened->launcher, passed, NULL);
}

/** Waits until the window's application started or its launcher answered; 1 for the first. */
static inline int has_application(const host_world *world, window *opened, double since) {
    cJSON *start = NULL;
    while ((start = application_start(world, opened->tag)) == NULL && !opened->answered &&
           runtime_now_milliseconds() - since < 2 * START_TIMEOUT) {
        opened->answered = program_wait(&opened->launcher, 10);
    }
    opened->started_after = runtime_now_milliseconds() - since;
    int started = start != NULL;
    cJSON_Delete(start);
    return started;
}

/** What the launcher answered, with what it wrote read, whether or not has_application saw it answer already. */
static inline int launcher_answer(window *opened) {
    if (!opened->answered) {
        return program_finish(&opened->launcher, START_TIMEOUT);
    }
    release_child(&opened->launcher.child);
    opened->launcher.out = read_text_file(opened->launcher.out_path);
    opened->launcher.err = read_text_file(opened->launcher.err_path);
    return opened->launcher.exit_code;
}

/** Closes the window as its user does; 1 when its launcher answered 0. */
static inline int close_window(const host_world *world, window *opened) {
    release_application(world, opened->tag);
    int answered = launcher_answer(opened) == 0;
    if (!answered) {
        fprintf(stderr, "%s: the launch answered %d: %s\n", opened->tag, opened->launcher.exit_code,
                opened->launcher.err == NULL ? "" : opened->launcher.err);
        check_failures++;
    }
    program_free(&opened->launcher);
    return answered;
}

/** Opens a window whose application reaches the provider; 0 with a failed check when it does not. */
static inline int open_window(host_world *world, window *opened, const char *tag) {
    double since = runtime_now_milliseconds();
    char text[64] = "";
    long process = 0;
    start_window(world, opened, tag);
    int started = has_application(world, opened, since);
    int reached = started && reaches_the_provider(&process);
    if (!reached) {
        if (started) {
            is_answered(text, sizeof text);
        }
        fprintf(stderr, "%s: the application %s after %.0f ms, and the front door answers \"%s\"\n", tag,
                started ? "started" : "did not start", opened->started_after, text);
        check_failures++;
    }
    return started;
}

static inline void expect_session_ended(const host_world *world, long front, long exporter) {
    CHECK(gone_within(front, END_MILLISECONDS));
    CHECK(gone_within(exporter, END_MILLISECONDS));
    stop_if_alive(front);
    stop_if_alive(exporter);
    (void)world;
}

static inline void end_world(host_world *world) {
    expect_session_ended(world, layer_pid(world, LOADER_ID), layer_pid(world, PROVIDER_IDENTITY));
    finish_world(world);
}

/** Has the process met under pid stand still or go on, failing the test when it is not proven to be that. */
static inline void hold_still(long pid, int still) {
    CHECK(hold_met_process(pid, still) == KNOWN_TOLD);
}

static inline int is_there(const host_world *world, const char *identity, const char *extension) {
    char name[256];
    snprintf(name, sizeof name, "processes/%s%s", identity, extension);
    char *path = runtime_joined(world->base.state, name);
    int there = spisor_probe_file(path) == SPISOR_FILE_PRESENT;
    spisor_memory_release(path);
    return there;
}

/**
 * Waits until identity's layer had its holders name nobody, as before its plugins end; 0 when it left at once.
 *
 * @implNote It does so under the lock of its holders. Stopped before it gave that up, it would have everybody wait until
 * the lock is old.
 */
static inline int is_leaving_as(const host_world *world, const char *identity, long layer) {
    double since = runtime_now_milliseconds();
    int is_held = 1;
    while (is_held && runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        is_held = is_there(world, identity, RUNTIME_JSON_EXTENSION) ||
                  is_there(world, identity, RUNTIME_HOLDERS_LOCK_EXTENSION);
        runtime_pause_milliseconds(is_held ? 5 : 0);
    }
    return !is_held && is_met_running(layer);
}

/** Whether plugin wrote its file of kind beside the file activations of the world. */
static inline int is_written_beside(const host_world *world, const char *activations, const char *plugin,
                                    const char *kind) {
    char name[256];
    snprintf(name, sizeof name, "%s.%s.%s", activations, plugin, kind);
    char *path = runtime_joined(world->base.root, name);
    int is_written = spisor_probe_file(path) == SPISOR_FILE_PRESENT;
    spisor_memory_release(path);
    return is_written;
}

/** Whether plugin, told to take long to leave, wrote what it writes last. */
static inline int has_saved_beside(const host_world *world, const char *activations, const char *plugin) {
    return is_written_beside(world, activations, plugin, "left");
}

/** Waits until plugin, told to take long to leave, begins to; 0 when it does not. */
static inline int begins_to_leave(const host_world *world, const char *activations, const char *plugin) {
    double since = runtime_now_milliseconds();
    while (!is_written_beside(world, activations, plugin, "leaving") &&
           runtime_now_milliseconds() - since < END_MILLISECONDS) {
        runtime_pause_milliseconds(5);
    }
    return is_written_beside(world, activations, plugin, "leaving");
}

/** Whether a log of the loader of any day holds text. */
static inline int is_logged(const host_world *world, const char *text) {
    char *logs = runtime_joined(world->base.user, "homes/" APPLICATION_ID "/logs");
    spisor_directory_listing days = {NULL, 0};
    int found = 0;
    CHECK(spisor_list_directory(logs, &days) == SPISOR_OK);
    for (size_t day = 0; day < days.count; day++) {
        char *folder = runtime_joined(logs, days.entries[day].name);
        spisor_directory_listing files = {NULL, 0};
        CHECK(spisor_list_directory(folder, &files) == SPISOR_OK);
        for (size_t index = 0; index < files.count; index++) {
            char *path = runtime_joined(folder, files.entries[index].name);
            char *log = read_text_file(path);
            found = found || (log != NULL && strstr(log, text) != NULL);
            spisor_memory_release(log);
            spisor_memory_release(path);
        }
        spisor_free_directory_listing(&files);
        spisor_memory_release(folder);
    }
    spisor_free_directory_listing(&days);
    spisor_memory_release(logs);
    return found;
}

/**
 * The provider of a session nobody holds any more is gone within its 10 seconds, by itself with its state saved, or as
 * it ended itself because its plugin hung, which only its log tells.
 */
static inline void expect_left_unwatched(const host_world *world, const char *activations, long provider, int saves) {
    CHECK(begins_to_leave(world, activations, PROVIDER));
    double since = runtime_now_milliseconds();
    CHECK(gone_within(provider, UNWATCHED_MILLISECONDS));
    printf("%s: the provider was waited for %.0f ms after it began to leave\n", activations,
           runtime_now_milliseconds() - since);
    CHECK(has_saved_beside(world, activations, PROVIDER) == saves);
    CHECK(!is_there(world, PROVIDER_IDENTITY, ".ready.json"));
    CHECK(is_logged(world, PROVIDER_IDENTITY " did not end within 10 seconds, so its process is ended: " PROVIDER
                           " has not left") == !saves);
    stop_if_alive(provider);
}

/** Waits until the front door answers from a provider again, answering how long it took, or -1. */
static inline double repaired_after(void) {
    double since = runtime_now_milliseconds();
    long process = 0;
    while (runtime_now_milliseconds() - since < REPAIR_MILLISECONDS) {
        if (reaches_the_provider(&process)) {
            return runtime_now_milliseconds() - since;
        }
        runtime_pause_milliseconds(20);
    }
    return -1;
}

/** The lock of identity's holders, which the layer takes too for every beat it reads and writes back. */
static inline runtime_holders_guard *lock_holders_of(const host_world *world, const char *identity) {
    char *problem = NULL;
    runtime_holders_guard *guard = NULL;
    char *lock = runtime_holders_path(world->base.state, identity, RUNTIME_HOLDERS_LOCK_EXTENSION, &problem);
    CHECK(lock != NULL && runtime_lock_holders(lock, runtime_now_milliseconds(), &guard) == SPISOR_OK);
    spisor_memory_release(lock);
    spisor_memory_release(problem);
    return guard;
}

#endif
