#include <math.h>
#include <stdio.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "allocation_failure.h"
#include "json_of.h"
#include "layers_look.h"
#include "layers_session.h"
#include "session_in_process.h"
#include "session_list.h"
#include "spisor/definition.h"
#include "spisor/json_allocation.h"

/**
 * @file
 * Fails every allocation of the calls of `layers` that start nothing, a look and those of an environment, requiring each
 * to answer as a clean run does or to say nothing but out of memory, and nothing left allocated.
 */

#define NOTE                                                                                                           \
    "{\"loader\":\"loader\",\"changed\":{\"ACME_PROXY\":{\"set\":\"intra,local\",\"before\":\"intra\"},"               \
    "\"ACME_MODEL\":{\"set\":\"m\"},\"ACME_KEY\":{\"secret\":true}}}"

static const runtime_variable users[] = {{"HOME", "/me"}, {"ACME_PROXY", "intra"}, {"ACME_KEY", "k"}};
static const runtime_variable given[] = {{"HOME", "/me"}, {"ACME_PROXY", "intra,local"}, {"ACME_MODEL", "m"}};
static const char *const secrets[] = {"ACME_KEY"};

static const runtime_layers_definition *service(void) {
    return runtime_layers_definition_of();
}

/** 1 for a right answer, 0 for a wrong one or a refusal, -1 for out of memory. */
static int outcome(spisor_status status, int is_right) {
    return status == SPISOR_OUT_OF_MEMORY ? -1 : status == SPISOR_OK && is_right;
}

static int add_note(void *unused) {
    (void)unused;
    runtime_layers_note_argument argument = {sizeof argument, FRONT, given, 3, users, 3, secrets, 1};
    runtime_layers_environment_answer answer = SPISOR_INIT(runtime_layers_environment_answer);
    spisor_status status = service()->add_note(NULL, &argument, &answer, NULL);
    int answered = outcome(status, answer.variable_count == 4);
    service()->release_environment_answer(NULL, &answer);
    return answered;
}

static int read_users(void *unused) {
    (void)unused;
    const runtime_variable inside[] = {given[0], given[1], given[2], {"SPISOR_LAUNCH", NOTE}};
    runtime_layers_note_argument argument = {sizeof argument, FRONT, inside, 4, NULL, 0, NULL, 0};
    runtime_layers_environment_answer answer = SPISOR_INIT(runtime_layers_environment_answer);
    spisor_status status = service()->users_environment(NULL, &argument, &answer, NULL);
    int answered = outcome(status, answer.variable_count == 2 && answer.kept_count == 1);
    service()->release_environment_answer(NULL, &answer);
    return answered;
}

/** @implNote What the session saw is made anew for each look, since a look adds to it for as long as the session lives. */
static int look(void *context) {
    runtime_layers_session *session = context;
    runtime_layers_look_answer answer = SPISOR_INIT(runtime_layers_look_answer);
    session->seen = cJSON_CreateObject();
    if (session->seen == NULL) {
        return -1;
    }
    spisor_status status = service()->look(NULL, session, &answer, NULL);
    double seen = runtime_number_or_nan(cJSON_GetObjectItemCaseSensitive(session->seen, "c"), "process");
    int answered = outcome(status, answer.layer_count == 1 && answer.layers[0].run == 1 && answer.plugin_count == 3 &&
                                       seen == (double)current_process_id());
    service()->release_look_answer(NULL, &answer);
    cJSON_Delete(session->seen);
    session->seen = NULL;
    return answered;
}

static void every_failure_of(const char *label, int (*run)(void *), void *context, allocation_failure_mode mode) {
    uint64_t attempt = 0;
    int ran_whole = 0;
    CHECK(run(context) == 1);
    while (check_failures == 0 && !ran_whole) {
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        int answered = run(context);
        ran_whole = attempt > 0 && !spisor_memory_failed();
        spisor_memory_fail_at(0);
        if (spisor_memory_live_blocks() != baseline || (answered != 1 && (attempt == 0 || ran_whole || answered != -1))) {
            fprintf(stderr, "%s: failing allocation %llu answered %d and left %lld blocks\n", label,
                    (unsigned long long)attempt, answered, (long long)(spisor_memory_live_blocks() - baseline));
            check_failures++;
        }
        attempt++;
    }
    printf("%s%s: failures 1 to %llu checked\n", label, allocation_failure_mode_name(mode), (unsigned long long)(attempt - 1));
}

/** A session as it is open, its front door this process. */
static runtime_layers_session open_session(void) {
    runtime_layers_session session;
    memset(&session, 0, sizeof session);
    session.place = (runtime_launch_place){.environment = parsed_json("{}"), .portable = places.portable,
                                           .state = places.state, .cache = places.cache};
    session.loader_id = FRONT;
    session.registration = cJSON_CreateObject();
    session.starts = parsed_json("[{\"language\": \"c\", \"hostId\": \"" FRONT "\"}]");
    session.is_open = 1;
    cJSON_AddStringToObject(session.registration, "home", places.portable);
    return session;
}

static void lay_session(void) {
    cJSON *front = parsed_json("{\"imports\": [], \"required\": [], \"run\": {}}");
    cJSON *list = parsed_json("{\"format\": 1, \"planned\": {\"acme-nib\": {\"language\": \"c\", \"provides\": [\"acme.x\", "
                              "\"acme.y\"]}, \"acme-quill\": {\"unread\": \"gone\"}}, \"missing\": {}}");
    cJSON *refusal = NULL;
    run_layer(FRONT, front);
    CHECK(runtime_write_session_list(state, FRONT, list, &refusal));
    cJSON_Delete(refusal);
    cJSON_Delete(list);
    cJSON_Delete(front);
}

/** @implNote The list of layers in the launch is another than the session began with, as the watch replaces that one. */
int main(void) {
    spisor_value_tree manifest;
    runtime_testing_install install;
    spisor_json_use_library_allocator();
    start_parent("layers");
    laid_out home = lay_loader(&manifest, &install);
    state = places.state;
    runtime_layers_session session = open_session();
    cJSON *replaced = parsed_json("[{\"language\": \"fixture-two\"}]");
    session.launch = (launch_session){.place = &session.place, .loader_id = FRONT, .layers = replaced,
                                      .holder = (double)current_process_id()};
    lay_session();
    for (int mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        every_failure_of("add_note", add_note, NULL, (allocation_failure_mode)mode);
        every_failure_of("users_environment", read_users, NULL, (allocation_failure_mode)mode);
        every_failure_of("look", look, &session, (allocation_failure_mode)mode);
    }
    cJSON_Delete(replaced);
    cJSON_Delete(session.starts);
    cJSON_Delete(session.registration);
    cJSON_Delete((cJSON *)session.place.environment);
    release(&home);
    spisor_value_release(&manifest);
    ((const runtime_places_definition *)runtime_places_definition_of())->release_answer(NULL, &places);
    finish_parent();
    return check_summary("out_of_memory_layers_test");
}
