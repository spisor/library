#include <math.h>
#include <stdio.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "allocation_failure.h"
#include "json_of.h"
#include "layers_look.h"
#include "layers_session.h"
#include "record_head.h"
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
    int answered = outcome(status, answer.variable_count == 3 && answer.kept_count == 1);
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

static int heard;

static void hear(void *context, const char *line, const char *fix, int is_passing) {
    (void)context;
    (void)is_passing;
    CHECK(fix != NULL && strstr(line, "could not give back") != NULL);
    heard++;
}

static int goes_on(void *context, runtime_wait wait) {
    (void)context;
    (void)wait;
    return 0;
}

static const runtime_caller listener = {NULL, hear, goes_on};

static void hold_exporter(void) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, EXPORTER, ".json", &problem);
    double self = (double)current_process_id();
    runtime_holders_record record = {NAN, NAN, NAN, &self, 1, NAN, NULL, NAN};
    CHECK(runtime_write_holders(path, &record) == SPISOR_OK);
    spisor_memory_release(path);
}

static size_t holders_of_exporter(void) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, EXPORTER, ".json", &problem);
    runtime_holders_record record = runtime_no_holders();
    CHECK(runtime_read_holders(path, &record));
    size_t count = record.count;
    runtime_free_holders(&record);
    spisor_memory_release(path);
    return count;
}

/** Has *session be open with one layer that this process holds and nobody runs. */
static void hold_one_layer(runtime_layers_session *session, const cJSON *layers) {
    hold_exporter();
    session->launch = (launch_session){.place = &session->place, .loader_id = FRONT, .layers = layers,
                                       .caller = &listener, .holder = (double)current_process_id(),
                                       .lock = SPISOR_MUTEX_INIT};
    runtime_condition_init(&session->launch.woken);
    session->is_open = 1;
}

/** Closes the session with allocation `attempt` failing, then again without; whether the first ran whole. */
static int is_closed_whole(runtime_layers_session *session, const cJSON *layers, allocation_failure_mode mode,
                           uint64_t attempt) {
    hold_one_layer(session, layers);
    fail_allocation(mode, attempt);
    spisor_status status = service()->close(NULL, session, NULL);
    int ran_whole = !spisor_memory_failed();
    spisor_memory_fail_at(0);
    size_t held = holders_of_exporter();
    CHECK(status == SPISOR_OK || (!ran_whole && status == SPISOR_OUT_OF_MEMORY));
    CHECK((status == SPISOR_OK) == (held == 0));
    CHECK((status == SPISOR_OK) == !session->is_open);
    CHECK(service()->close(NULL, session, NULL) == SPISOR_OK && !session->is_open && holders_of_exporter() == 0);
    if (check_failures != 0) {
        fprintf(stderr, "close: failing allocation %llu answered %d and left %d holders\n", (unsigned long long)attempt,
                (int)status, (int)held);
    }
    return ran_whole;
}

/** A hold that stays keeps a layer alive for as long as this program runs, so the program has to hear of it. */
static void a_close_that_cannot_give_a_hold_back_says_so(runtime_layers_session *session, const cJSON *layers) {
    for (int mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        uint64_t attempt = 1;
        CHECK(is_closed_whole(session, layers, (allocation_failure_mode)mode, 0));
        while (check_failures == 0 && !is_closed_whole(session, layers, (allocation_failure_mode)mode, attempt)) {
            attempt++;
        }
        printf("close%s: failures 1 to %llu checked\n", allocation_failure_mode_name((allocation_failure_mode)mode),
               (unsigned long long)(attempt - 1));
    }
}

static void a_close_tells_of_a_hold_that_is_refused(runtime_layers_session *session, const cJSON *layers) {
    char *problem = NULL;
    char *lock = runtime_holders_path(state, EXPORTER, RUNTIME_HOLDERS_LOCK_EXTENSION, &problem);
    heard = 0;
    hold_one_layer(session, layers);
    CHECK(spisor_make_directories(lock) == SPISOR_OK);
    CHECK(service()->close(NULL, session, NULL) == SPISOR_OK && !session->is_open);
    CHECK(heard == 1 && holders_of_exporter() == 1);
    spisor_memory_release(lock);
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
    cJSON *layers = parsed_json("[{\"language\": \"fixture-two\", \"hostId\": \"" EXPORTER "\"}]");
    a_close_that_cannot_give_a_hold_back_says_so(&session, layers);
    a_close_tells_of_a_hold_that_is_refused(&session, layers);
    cJSON_Delete(layers);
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
