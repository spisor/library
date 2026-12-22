#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"
#include "file_times.h"
#include "holders.h"
#include "json_of.h"
#include "launch_session.h"
#include "processes_ready.h"
#include "scratch_directory.h"
#include "session_wire.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#define NO_EXECUTABLE "C:/no-such-folder/no-such-program.exe"
#else
#include <unistd.h>
#define current_process_id() getpid()
#define NO_EXECUTABLE "/no-such-folder/no-such-program"
#endif

/**
 * @file
 * Fails every allocation of a launch joining a session, holding it for its application, watching it and leaving it,
 * and of one whose exporter ended and cannot be started again, requiring each to answer as a clean run does or to say
 * nothing but out of memory, and nothing left allocated. The living layers are this process, so no process starts.
 */

#define FRONT "loader"
#define EXPORTER "loader.fixture-two"

static char state[1024];
static allocation_failure_mode failure_mode;

static cJSON *parsed_json(const char *text) {
    cJSON *tree = cJSON_Parse(text);
    CHECK(tree != NULL);
    return tree;
}

static void run_layer(const char *identity, const cJSON *session) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, ".json", &problem);
    double self = (double)current_process_id();
    runtime_holders_record record = {self, runtime_now_milliseconds(), 5000, &self, 1};
    runtime_processes_publication publication = {state, identity, self, NULL, NULL, NULL, 0, session, NULL};
    cJSON *refusal = NULL;
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    CHECK(runtime_processes_ready(&publication, &refusal));
    cJSON_Delete(refusal);
    spisor_memory_release(path);
}

static void end_layer(const char *identity) {
    char path[1200];
    snprintf(path, sizeof path, "%s/processes/%s.json", state, identity);
    remove(path);
}

/** Lays a front door importing from an exporter beside it, the exporter ended unless exporter_lives. */
static void lay_session(const runtime_session_place *place, int exporter_lives) {
    cJSON *languages = parsed_json("[\"fixture-two\"]");
    cJSON *refusal = NULL;
    cJSON *front = parsed_json("{\"imports\": [], \"run\": {}}");
    cJSON *exporter = parsed_json("{\"imports\": [], \"run\": {}, \"uncrossed\": true}");
    cJSON *wire = runtime_make_session_wire(place, languages, &refusal);
    CHECK(wire != NULL && refusal == NULL);
    const char *endpoint = cJSON_GetStringValue(
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(wire, "endpoints"), "fixture-two"));
    cJSON_AddItemToArray(cJSON_GetObjectItemCaseSensitive(front, "imports"), cJSON_CreateString(endpoint));
    cJSON_AddStringToObject(exporter, "listens", endpoint);
    run_layer(FRONT, front);
    run_layer(EXPORTER, exporter);
    if (!exporter_lives) {
        end_layer(EXPORTER);
    }
    cJSON_Delete(wire);
    cJSON_Delete(exporter);
    cJSON_Delete(front);
    cJSON_Delete(languages);
    cJSON_Delete(refusal);
}

/** Opens, holds, watches and leaves the session: 1 opened, 0 refused, -1 out of memory. */
static int run_launch(const host_context *context, const cJSON *starts, const cJSON *layers) {
    cJSON *refusal = NULL;
    launch_session session = {.context = context, .loader_id = FRONT, .starts = starts, .layers = layers,
                              .holder = (double)current_process_id()};
    int opened = host_open_session(&session, &refusal);
    int answered = opened ? 1 : refusal != NULL ? 0 : -1;
    if (opened) {
        host_hold_for_application(&session, (double)current_process_id());
        host_watch_session(&session);
        host_close_session(&session);
    }
    cJSON_Delete(refusal);
    return answered;
}

static void every_failure_of(const char *label, const host_context *context, const cJSON *starts, const cJSON *layers,
                             int exporter_lives, int expected) {
    runtime_session_place place = {state, FRONT, "c", context->environment};
    uint64_t attempt = 0;
    int ran_whole = 0;
    while (check_failures == 0 && !ran_whole) {
        lay_session(&place, exporter_lives);
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(failure_mode, attempt);
        int answered = run_launch(context, starts, layers);
        ran_whole = attempt > 0 && !spisor_memory_failed();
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

int main(void) {
    host_context context;
    spisor_json_use_library_allocator();
    memset(&context, 0, sizeof context);
    snprintf(state, sizeof state, "%s/oom-launch", SESSION_SCRATCH_PATH);
    start_empty_directory(state);
    context.state = state;
    context.environment = parsed_json("{}");
    cJSON *layers = parsed_json("[{\"language\": \"c\", \"hostId\": \"" FRONT "\"}, "
                                "{\"language\": \"fixture-two\", \"hostId\": \"" EXPORTER "\"}]");
    cJSON *starts = parsed_json("{\"" FRONT "\": {\"executable\": \"" NO_EXECUTABLE "\", \"arguments\": []}, "
                                "\"" EXPORTER "\": {\"executable\": \"" NO_EXECUTABLE "\", \"arguments\": []}}");
    for (failure_mode = FAIL_ONE_ALLOCATION; failure_mode < ALLOCATION_FAILURE_MODES; failure_mode++) {
        every_failure_of("a launch joining a session", &context, starts, layers, 1, 1);
        every_failure_of("a launch whose exporter cannot start", &context, starts, layers, 0, 0);
    }
    cJSON_Delete(starts);
    cJSON_Delete(layers);
    cJSON_Delete(context.environment);
    return check_summary("out_of_memory_launch_session_test");
}
