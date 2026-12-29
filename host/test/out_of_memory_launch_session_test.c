#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"
#include "failure_parts.h"
#include "file_times.h"
#include "holders.h"
#include "json_of.h"
#include "launch_session.h"
#include "paths.h"
#include "processes_ready.h"
#include "runtime/places.h"
#include "runtime_testing_fixture.h"
#include "thread.h"
#include "session_repair.h"
#include "session_wire.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

#if defined(_WIN32)
#define NO_EXECUTABLE "C:/no-such-folder/no-such-program.exe"
#else
#define NO_EXECUTABLE "/no-such-folder/no-such-program"
#endif

/**
 * @file
 * Fails every allocation of a launch joining a session, holding it for its application, watching it and leaving it,
 * of one whose exporter ended and cannot be started again, and of a watch that finds its exporter ended, one its front
 * door needs or not, requiring each to answer as a clean run does or to say nothing but out of memory, and nothing left
 * allocated. The living layers are this process, so no process starts. The loader is one of a home runtime-testing lays out,
 * since a session begins with the list of what its settings enable.
 */

#define FRONT "loader"
#define EXPORTER "loader.fixture-two"
/** An id no system gives a process. */
#define NO_PROCESS 4294967294.0
#define WATCHED_LOOKS 3
#define FRONT_DOOR "{\"id\": \"door\", \"version\": \"1.0.0\", \"language\": \"c\", \"entry\": \"index.js\"}"
#define NO_START "\"executable\": \"" NO_EXECUTABLE "\", \"arguments\": []"

static const char *state;
static runtime_places_answer places;
static allocation_failure_mode failure_mode;

static cJSON *parsed_json(const char *text) {
    cJSON *tree = cJSON_Parse(text);
    CHECK(tree != NULL);
    return tree;
}

/** Has identity's layer run as pid, held by this process. */
static void run_layer_as(const char *identity, double pid, const cJSON *session) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, ".json", &problem);
    double self = (double)current_process_id();
    runtime_holders_record record = {pid, runtime_now_milliseconds(), 5000, &self, 1, NAN, NULL, runtime_clock_milliseconds()};
    runtime_processes_publication publication = {state, identity, pid, NULL, NULL, NULL, 0, session, NULL, 0, 0};
    cJSON *refusal = NULL;
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
    spisor_memory_release(path);
}

static void run_layer(const char *identity, const cJSON *session) {
    run_layer_as(identity, (double)current_process_id(), session);
}

static void end_layer(const char *identity) {
    char path[1200];
    snprintf(path, sizeof path, "%s/processes/%s.json", state, identity);
    remove(path);
}

/** The exporter's last record as a process wrote it that no longer runs, laid ahead since writing it allocates. */
static void crash_exporter(void) {
    char ready[1200];
    char left[1200];
    snprintf(ready, sizeof ready, "%s/processes/%s.ready.json", state, EXPORTER);
    snprintf(left, sizeof left, "%s/left.ready.json", state);
    remove(ready);
    CHECK(rename(left, ready) == 0);
    end_layer(EXPORTER);
}

static void lay_crashed_record(const cJSON *session) {
    char ready[1200];
    char left[1200];
    snprintf(ready, sizeof ready, "%s/processes/%s.ready.json", state, EXPORTER);
    snprintf(left, sizeof left, "%s/left.ready.json", state);
    run_layer_as(EXPORTER, NO_PROCESS, session);
    remove(left);
    CHECK(rename(ready, left) == 0);
}

static void remove_wire(void) {
    char path[1200];
    snprintf(path, sizeof path, "%s/wire/%s.json", state, FRONT);
    remove(path);
}

/** What becomes of the exporter: it lives, ended before the launch, or ends once the launch is open. */
typedef enum exporter_fate { EXPORTER_LIVES, EXPORTER_ENDED, EXPORTER_ENDS, NEEDED_EXPORTER_ENDS } exporter_fate;

/** Lays a front door importing from an exporter beside it. */
static void lay_session(const runtime_session_place *place, exporter_fate fate) {
    cJSON *languages = parsed_json("[\"fixture-two\"]");
    cJSON *refusal = NULL;
    cJSON *front = parsed_json("{\"imports\": [], \"required\": [], \"run\": {}}");
    cJSON *exporter = parsed_json("{\"imports\": [], \"run\": {}, \"uncrossed\": true}");
    cJSON *wire = runtime_make_session_wire(place, languages, &refusal);
    CHECK(wire != NULL && refusal == NULL);
    const char *endpoint = cJSON_GetStringValue(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(wire, "endpoints"), "fixture-two"));
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(front, "imports"), cJSON_CreateString(endpoint));
    if (fate == NEEDED_EXPORTER_ENDS || fate == EXPORTER_ENDED) {
        cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(front, "required"), cJSON_CreateString(endpoint));
    }
    cJSON_AddStringToObject(exporter, "listens", endpoint);
    run_layer(FRONT, front);
    lay_crashed_record(exporter);
    run_layer(EXPORTER, exporter);
    if (fate == EXPORTER_ENDED) {
        crash_exporter();
    }
    cJSON_Delete(wire);
    cJSON_Delete(exporter);
    cJSON_Delete(front);
    cJSON_Delete(languages);
    cJSON_Delete(refusal);
}

static int ends_while_watched(exporter_fate fate) {
    return fate == EXPORTER_ENDS || fate == NEEDED_EXPORTER_ENDS;
}

/**
 * Opens, holds, watches and leaves the session: 1 opened, 0 refused, -1 out of memory. The allocation at attempt fails,
 * counted from the launch, or from the exporter's end when it ends while watched.
 */
static int run_launch(const host_context *context, const cJSON *starts, const cJSON *layers, exporter_fate fate,
                      uint64_t attempt) {
    cJSON *refusal = NULL;
    launch_session session = {.context = context, .loader_id = FRONT, .starts = starts, .layers = layers,
                              .holder = (double)current_process_id()};
    if (!ends_while_watched(fate)) {
        fail_allocation(failure_mode, attempt);
    }
    int opened = host_open_session(&session, &refusal);
    int answered = opened ? 1 : refusal != NULL ? 0 : -1;
    if (opened) {
        host_hold_for_application(&session, (double)current_process_id());
        if (ends_while_watched(fate)) {
            crash_exporter();
            fail_allocation(failure_mode, attempt);
        }
        for (int look = 0; look < (ends_while_watched(fate) ? WATCHED_LOOKS : 1); look++) {
            host_watch_session(&session);
        }
        host_close_session(&session);
    }
    cJSON_Delete(refusal);
    return answered;
}

static void every_failure_of(const char *label, const host_context *context, const cJSON *starts, const cJSON *layers,
                             exporter_fate fate, int expected) {
    runtime_session_place place = {state, FRONT, "c", context->environment};
    uint64_t attempt = 0;
    uint64_t allocations = 0;
    int ran_whole = 0;
    while (check_failures == 0 && !ran_whole) {
        remove_wire();
        lay_session(&place, fate);
        int64_t baseline = spisor_memory_live_blocks();
        int answered = run_launch(context, starts, layers, fate, attempt);
        if (attempt == 0) {
            allocations = spisor_memory_attempts();
        } else {
            ran_whole = ends_failure_loop(label, attempt, allocations, spisor_memory_failed());
        }
        spisor_memory_fail_at(0);
        if (spisor_memory_live_blocks() != baseline || (answered != expected && (attempt == 0 || answered != -1))) {
            fprintf(stderr, "%s: failing allocation %llu answered %d and left %lld blocks\n", label,
                    (unsigned long long)attempt, answered, (long long)(spisor_memory_live_blocks() - baseline));
            check_failures++;
        }
        attempt++;
    }
    printf("%s%s: failures 1 to %llu checked\n", label, allocation_failure_mode_name(failure_mode),
           (unsigned long long)(attempt - 1));
}

/** One launch or watch whose every allocation is failed, each a run of its own beside the others under ctest. */
typedef struct failing_part {
    const char *name;
    const char *label;
    exporter_fate fate;
    int expected;
} failing_part;

static const failing_part parts[] = {{"joining", "a launch joining a session", EXPORTER_LIVES, 1},
                                     {"unstartable", "a launch whose exporter cannot start", EXPORTER_ENDED, 0},
                                     {"optional", "a watch whose exporter ended", EXPORTER_ENDS, 1},
                                     {"needed", "a watch whose needed exporter ended", NEEDED_EXPORTER_ENDS, 1}};

static int is_asked(int count, char **arguments, int at, const char *name) {
    return count <= at || strcmp(arguments[at], name) == 0;
}

/** Lays out the home of a loader named FRONT with one plugin, its places then in `places`. */
static laid_out lay_loader(spisor_value_tree *manifest, runtime_testing_install *install) {
    runtime_boot_library libraries[2];
    runtime_places_resolve_argument resolve = SPISOR_INIT(runtime_places_resolve_argument);
    spisor_refusal refusal = SPISOR_INIT(spisor_refusal);
    const runtime_places_definition *service = (const runtime_places_definition *)runtime_places_definition_of();
    *manifest = tree_of(parsed_json(FRONT_DOOR));
    install->manifest = &manifest->root;
    install->entry_source = entry_source;
    install->settings = NULL;
    default_libraries(libraries);
    runtime_testing_home_argument argument = home_argument(base, install, 1, libraries);
    argument.host_id = FRONT;
    laid_out home = lay_out_argument(&argument);
    CHECK(home.status == SPISOR_OK);
    resolve.environment = home.answer.variables;
    resolve.environment_count = home.answer.variable_count;
    places.size = (uint32_t)sizeof places;
    CHECK(service->resolve(NULL, &resolve, &places, &refusal) == SPISOR_OK);
    service->release_refusal(NULL, &refusal);
    return home;
}

/** Every part in both failure modes, or the part and the mode, `once` or `sticky`, the arguments name. */
int main(int count, char **arguments) {
    host_context context;
    spisor_value_tree manifest;
    runtime_testing_install install;
    spisor_json_use_library_allocator();
    memset(&context, 0, sizeof context);
    start_parent("launch");
    laid_out home = lay_loader(&manifest, &install);
    state = places.state;
    context.state = places.state;
    context.cache = places.cache;
    context.portable = places.portable;
    context.environment = parsed_json("{}");
    cJSON *layers = parsed_json("[{\"language\": \"c\", \"hostId\": \"" FRONT "\", " NO_START "}, "
                                "{\"language\": \"fixture-two\", \"hostId\": \"" EXPORTER "\", " NO_START "}]");
    int ran = 0;
    cJSON *starts = parsed_json("{\"" FRONT "\": {" NO_START "}, \"" EXPORTER "\": {" NO_START "}}");
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        const char *mode = failure_mode == FAIL_ONE_ALLOCATION ? "once" : "sticky";
        for (size_t index = 0; index < sizeof parts / sizeof *parts; index++) {
            const failing_part *part = &parts[index];
            if (is_asked(count, arguments, 1, part->name) && is_asked(count, arguments, 2, mode)) {
                every_failure_of(part->label, &context, starts, layers, part->fate, part->expected);
                ran++;
            }
        }
    }
    cJSON_Delete(starts);
    cJSON_Delete(layers);
    cJSON_Delete(context.environment);
    CHECK(ran > 0);
    release(&home);
    spisor_value_release(&manifest);
    ((const runtime_places_definition *)runtime_places_definition_of())->release_answer(NULL, &places);
    finish_parent();
    return check_summary("out_of_memory_launch_session_test");
}
