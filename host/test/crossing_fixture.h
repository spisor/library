#ifndef HOST_TEST_CROSSING_FIXTURE_H
#define HOST_TEST_CROSSING_FIXTURE_H

/**
 * @file
 * A world of two layers, a TypeScript consumer holding the front door and a C provider, whose contract
 * crossing/library.json publishes in both: weivel/typescript's bundled program and weivel/c's, started by
 * spisor-host launch. The consumer reports what it was answered and the provider what it heard, each a line of the
 * activations file, so a release is counted where it arrives and not where it was sent.
 */

#include "c_plugin_fixture.h"
#include "manifest_fixture.h"

#define CONSUMER "crossing-consumer"
#define PROVIDER "crossing-provider"
#define PROVIDER_IDENTITY LOADER_ID ".c"
/** The one library id, beside runtime, an install names in a language host's boot hint. */
#define HINTED_LIBRARY "forebay-library"
/** Beside the activations file, what the consumer is asked for: `calls`, `wait`, or a name to greet. */
#define REQUEST "activations.txt.request"
#define SUITE "wire"
/** runtime's own interval between a run's prunes: an importer leaves within two, its exporter within one more. */
#define RUNTIME_PRUNE_MILLISECONDS 5000
#define LAYER_STOP_MILLISECONDS (RUNTIME_PRUNE_MILLISECONDS * 3 + STOP_ALLOWANCE)
/** How often a session being repaired is asked again, whose consumer may take a request and end before it calls. */
#define ASK_AGAIN_MILLISECONDS 1000

/**
 * One launch of the loader: its launcher, its application's tag, the processes of its two layers and the endpoint
 * between them, freed by who opened it.
 */
typedef struct session {
    program launcher;
    const char *tag;
    long consumer;
    long provider;
    char *endpoint;
} session;

/** Lists plugin id in language, its members the JSON members beginning with a comma, its entry the file at entry. */
static inline void list_crossing_plugin(host_world *world, const char *id, const char *language, const char *members,
                                 const char *entry) {
    char manifest[1024];
    char folder_rest[128];
    snprintf(manifest, sizeof manifest,
             "{\"id\": \"%s\", \"importName\": \"%s\", \"version\": \"1.0.0\", \"language\": \"%s\", "
             "\"entry\": \"%s\"%s}",
             id, id, language, file_name_of(entry), members);
    snprintf(folder_rest, sizeof folder_rest, "inputs/%s", id);
    char *folder = runtime_joined(world->base.root, folder_rest);
    char *manifest_path = runtime_joined(folder, "plugin.json");
    write_manifest_in(folder, manifest);
    list_built_plugin(world, manifest_path, entry);
    spisor_memory_release(manifest_path);
    spisor_memory_release(folder);
}

static inline void list_contract_library(install_base *base) {
    cJSON *item = catalog_item(base, HINTED_LIBRARY, "library", NULL, "1.0.0");
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", "library.json", CROSSING_DECLARATION_PATH);
    list_platform_copy(base, item, HINTED_LIBRARY, "1.0.0", file_name_of(CROSSING_LIBRARY_PATH), CROSSING_LIBRARY_PATH);
}

static inline void list_staged_runtime(install_base *base) {
    char *folder = runtime_joined(STAGED_BUNDLES_PATH, "runtime");
    list_runtime_staged_in(base, folder);
    spisor_memory_release(folder);
}

static inline void install_crossing_world(host_world *world, const char *label) {
    start_world_at(world, SUITE, label);
    install_fake_application(world);
    install_base *base = &world->base;
    list_native_spisor_host(base, "1.0.0");
    list_staged_runtime(base);
    list_contract_library(base);
    list_loader_requiring(base, LOADER_ID, "1.0.0",
                          application_json(APPLICATION_ID, APPLICATION_ID, "{\"fake\": \"fixture-pkg\"}"), "[]", 0, "[]",
                          "[\"" CONSUMER "\", \"" PROVIDER "\"]");
    list_crossing_plugin(world, CONSUMER, "typescript", ", \"capabilities\": {\"consumes\": [\"crossing.words\"]}",
                         CROSSING_CONSUMER_PATH);
    list_crossing_plugin(world, PROVIDER, "c", ", \"capabilities\": {\"provides\": [\"crossing.words\"]}",
                         CROSSING_PROVIDER_PATH);
    list_staged_c_host(base);
    list_language_host_staged_in(base, "typescript", "javascript", CROSSING_TYPESCRIPT_HOST_PATH);
    write_catalog(base);
    char path[4096];
    snprintf(path, sizeof path, "%s" PATH_SEPARATOR "%s", world->bin, CROSSING_NODE_DIRECTORY);
    CHECK(world_install(world, NULL, path) == 0);
}

/** The endpoint the session's wire record names for the c layer; freed, NULL when it names none. */
static inline char *recorded_endpoint(const host_world *world) {
    cJSON *record = json_in(world->base.state, "wire/" LOADER_ID ".json");
    const char *endpoint = text_at(cJSON_GetObjectItemCaseSensitive(record, "endpoints"), "c");
    char *copy = endpoint == NULL ? NULL : copy_text(endpoint);
    cJSON_Delete(record);
    return copy;
}

#if defined(_WIN32)

static inline int is_open(const char *endpoint) {
    wchar_t *wide = wide_of(endpoint);
    int open = WaitNamedPipeW(wide, 1) || GetLastError() != ERROR_FILE_NOT_FOUND;
    spisor_memory_release(wide);
    return open;
}

#else

/** Whether the socket or the lock the exporter keeps beside it stands. */
static inline int is_open(const char *endpoint) {
    char lock[1200];
    struct stat found;
    snprintf(lock, sizeof lock, "%s.lock", endpoint);
    return lstat(endpoint, &found) == 0 || lstat(lock, &found) == 0;
}

#endif

static inline long layer_pid(const host_world *world, const char *identity) {
    cJSON *holders = holders_of(world, identity);
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(holders, "pid");
    long found = cJSON_IsNumber(pid) ? (long)pid->valuedouble : 0;
    cJSON_Delete(holders);
    meet_process(found);
    return found;
}

/** Waits for the application tagged tag to start, or for its launcher to answer first, which it kills when neither. */
static inline int application_started(const host_world *world, session *opening) {
    double started = runtime_now_milliseconds();
    cJSON *start = NULL;
    int answered = 0;
    while ((start = application_start(world, opening->tag)) == NULL && !answered &&
           runtime_now_milliseconds() - started < START_TIMEOUT) {
        answered = program_wait(&opening->launcher, 25);
    }
    cJSON_Delete(start);
    return start != NULL;
}

/** Launches the loader; 1 once its application started, 0 with a failed check saying why the launch refused. */
static inline int open_session(host_world *world, session *opening, const char *tag) {
    const char *passed[] = {tag, "0", NULL};
    memset(opening, 0, sizeof *opening);
    opening->tag = tag;
    launch(world, &opening->launcher, passed, NULL);
    if (!application_started(world, opening)) {
        kill_child(&opening->launcher.child);
        release_child(&opening->launcher.child);
        char *said = read_text_file(opening->launcher.err_path);
        fprintf(stderr, "the launch of %s started no application: %s\n", tag, said);
        check_failures++;
        spisor_memory_release(said);
        return 0;
    }
    opening->consumer = layer_pid(world, LOADER_ID);
    opening->provider = layer_pid(world, PROVIDER_IDENTITY);
    opening->endpoint = recorded_endpoint(world);
    CHECK(opening->consumer > 0 && opening->provider > 0 && opening->consumer != opening->provider);
    CHECK(opening->endpoint != NULL && is_open(opening->endpoint));
    return 1;
}

/** Ends the application and waits for its launcher, not for the layers, which leave at their next prune. */
static inline void close_application(host_world *world, session *closing) {
    release_application(world, closing->tag);
    if (program_finish(&closing->launcher, START_TIMEOUT) != 0) {
        fprintf(stderr, "the launch answered %d: %s\n", closing->launcher.exit_code, closing->launcher.err);
        check_failures++;
    }
    program_free(&closing->launcher);
}

static inline void expect_gone(long pid, const char *layer) {
    if (pid > 0 && !gone_within(pid, LAYER_STOP_MILLISECONDS)) {
        fprintf(stderr, "the %s layer, process %ld, outlived its session\n", layer, pid);
        check_failures++;
        stop_if_alive(pid);
    }
}

static inline void expect_closed(const char *endpoint, const char *label) {
    if (endpoint != NULL && is_open(endpoint)) {
        fprintf(stderr, "%s: %s was left behind\n", label, endpoint);
        check_failures++;
    }
}

/** The lines of the activations file beginning with start; freed. */
static inline char *reported_by(const host_world *world, const char *start) {
    char *text = text_in(world->activations, "");
    char *kept = spisor_memory_allocate_zeroed(text == NULL ? 1 : strlen(text) + 1, 1);
    for (const char *line = text; line != NULL && *line != 0;) {
        const char *end = strchr(line, '\n');
        size_t length = end == NULL ? strlen(line) : (size_t)(end - line) + 1;
        if (strncmp(line, start, strlen(start)) == 0) {
            strncat(kept, line, length);
        }
        line += length;
    }
    spisor_memory_release(text);
    return kept;
}

static inline void await_report(const host_world *world, const char *line) {
    char *text = await_activations_holding(world, line);
    expect_contains(text, line, "what the plugins reported");
    spisor_memory_release(text);
}

static inline void greeting_of(const char *name, char *greeting, size_t capacity) {
    snprintf(greeting, capacity, "consumer was told hello, %s, from C\n", name);
}

/** Asks the consumer of the running session, once, to greet name, and expects the C provider's answer. */
static inline void expect_greeted(const host_world *world, const char *name) {
    char greeting[128];
    greeting_of(name, greeting, sizeof greeting);
    write_in(world->base.root, REQUEST, name);
    await_report(world, greeting);
}

/** Asks as an application would that goes on after an error, until the C provider answers. */
static inline void expect_greeted_again(const host_world *world, const char *name) {
    char greeting[128];
    double started = runtime_now_milliseconds();
    double asked = 0;
    char *text = NULL;
    greeting_of(name, greeting, sizeof greeting);
    while ((text == NULL || strstr(text, greeting) == NULL) && runtime_now_milliseconds() - started < START_TIMEOUT) {
        if (runtime_now_milliseconds() - asked > ASK_AGAIN_MILLISECONDS) {
            write_in(world->base.root, REQUEST, name);
            asked = runtime_now_milliseconds();
        }
        spisor_memory_release(text);
        runtime_pause_milliseconds(25);
        text = text_in(world->activations, "");
    }
    expect_contains(text, greeting, "a window going on after its provider was killed");
    spisor_memory_release(text);
}

#endif
