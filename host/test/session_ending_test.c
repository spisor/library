#include <math.h>
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "file_times.h"
#include "process_alive.h"
#include "scratch_directory.h"
#include "session_ending.h"
#include "session_endpoint.h"
#include "session_forming.h"
#include "session_look.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "thread.h"

/**
 * @file
 * A layer that ends again and again is started again at once, after 2 and after 8 seconds, then given up, whoever notes
 * the end: a launch, a repair, or one that could not start it. Its last run's socket is gone after each. A front door
 * that ends as what is beside it is completed is left for the next look to count.
 */

#define STATE RUNTIME_SCRATCH_PATH "/session-ending"
/** Apart from STATE, which Windows could not empty while the program started here has it open. */
#define FRONT_STATE RUNTIME_SCRATCH_PATH "/session-ending-front"
#define LANGUAGE "two"
/** No system gives a process this number. */
#define ENDED_PROCESS 2000000000
/** How much later than its end the time may be read here, on a machine with other work. */
#define READING_MILLISECONDS 1500

typedef int (*end_noter)(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal);

static int at_failed_launch(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    (void)layer;
    return runtime_note_failed_launch(session, wire, refusal);
}

static int beside_front(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    runtime_layer_look look;
    int noted = runtime_look_at_layer(STATE, runtime_layer_identity(layer), &look) &&
                runtime_note_beside_front(session, wire, layer, &look, refusal);
    runtime_end_look(&look);
    return noted;
}

/** The layer had joined again before it ended. */
static int with_new_front(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    return runtime_set_layer_back(wire, LANGUAGE, 0) && runtime_note_with_front(session, wire, layer, refusal);
}

static int as_unstartable(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    cJSON *problem = cJSON_Parse("{\"message\": \"no program\", \"fix\": \"install it\"}");
    int noted = runtime_note_unstartable(session, wire, layer, problem, refusal);
    cJSON_Delete(problem);
    return noted;
}

/** Has the layer have run, one after the other told apart by run, until it ended a moment ago. */
static void end_run(int run) {
    char text[256];
    snprintf(text, sizeof text, "{\"format\":1,\"pid\":%d,\"started\":%d,\"publishedAt\":%.0f}",
             ENDED_PROCESS, run, runtime_now_milliseconds());
    CHECK(spisor_replace_file(STATE "/processes/door.two.ready.json", (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

/** The endpoint the session has the layer listen at, with what a run that ended leaves there. */
static char *listen_anew(const launch_session *session, cJSON *wire) {
    runtime_session_place place = runtime_place_of_session(session);
    cJSON *endpoints = cJSON_GetObjectItemCaseSensitive(wire, "endpoints");
    cJSON *refusal = NULL;
    char *endpoint = runtime_name_endpoint(&place, &refusal);
    CHECK(endpoint != NULL && refusal == NULL);
    cJSON_DeleteItemFromObjectCaseSensitive(endpoints, LANGUAGE);
    CHECK(cJSON_AddStringToObject(endpoints, LANGUAGE, endpoint) != NULL);
#if !defined(_WIN32)
    CHECK(spisor_replace_file(endpoint, (const uint8_t *)"", 0) == SPISOR_OK);
#endif
    cJSON_Delete(refusal);
    return endpoint;
}

/**
 * Whether due is pause after since, or later by what reading the time may take.
 *
 * @implNote Compared as sums, as due is made: just below a power of two the sum is rounded more coarsely than since, so
 * their difference can come out less than pause.
 */
static int is_paused(double due, double since, double pause) {
    return due >= since + pause && due <= since + pause + READING_MILLISECONDS;
}

/** The sum passes 2^21 milliseconds, a machine up for 35 minutes. */
static void a_pause_from_the_very_time_read_is_whole(void) {
    double since = 2095152.0001;
    CHECK(is_paused(since + 8000, since, 8000));
    CHECK(!is_paused(since + 7999, since, 8000));
    CHECK(!is_paused(since + 8001 + READING_MILLISECONDS, since, 8000));
}

/** A layer without a pause may also just be started with the front door, no repair of it noted. */
static void expect_paused(const cJSON *wire, double since, double pause, const char *label) {
    if (pause == 0 && runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_NONE) {
        return;
    }
    double due = runtime_repair_time(wire, LANGUAGE, "due");
    if (runtime_repair_of(wire, LANGUAGE) != RUNTIME_REPAIR_AGAIN || !is_paused(due, since, pause)) {
        fprintf(stderr, "%s: started again after %.4f ms, not %.0f\n", label, due - since, pause);
        check_failures++;
    }
}

static void each_end_pauses_longer_until_it_is_given_up(end_noter note, runtime_absence_cause cause, int leaves_socket,
                                                        const char *label) {
    static const double pauses[] = {0, 2000, 8000};
    start_empty_directory(STATE);
    CHECK(spisor_make_directories(STATE "/processes") == SPISOR_OK);
    runtime_launch_place place = {.environment = cJSON_CreateObject(), .state = STATE, .cache = STATE};
    cJSON *layers = cJSON_Parse("[{\"hostId\": \"door\", \"language\": \"one\"}, "
                                "{\"hostId\": \"door.two\", \"language\": \"two\", \"plugins\": {\"far\": \"1.0.0\"}}]");
    launch_session session = {.place = &place, .loader_id = "door", .layers = layers,
                              .started = cJSON_CreateObject(), .met = cJSON_CreateObject()};
    cJSON *refusal = NULL;
    cJSON *wire = runtime_new_session_wire(&refusal);
    for (int end = 0; end <= 3; end++) {
        char *endpoint = listen_anew(&session, wire);
        end_run(end + 1);
        double since = runtime_clock_milliseconds();
        CHECK(note(&session, wire, cJSON_GetArrayItem(layers, 1), &refusal) && refusal == NULL);
        CHECK(runtime_layer_ends(wire, LANGUAGE, runtime_now_milliseconds()) == end + 1);
        if (end < 3) {
            expect_paused(wire, since, pauses[end], label);
        }
        CHECK(leaves_socket || spisor_probe_file(endpoint) == SPISOR_FILE_MISSING);
        spisor_memory_release(endpoint);
    }
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_AWAY && runtime_layer_cause(wire, LANGUAGE) == cause);
    cJSON_Delete(refusal);
    cJSON_Delete(wire);
    cJSON_Delete(session.met);
    cJSON_Delete(session.started);
    cJSON_Delete(layers);
    cJSON_Delete(place.environment);
}

/** Its program is this test, which ends at once when told a word. */
static void a_front_door_that_ended_is_not_started_uncounted(const char *program) {
    start_empty_directory(FRONT_STATE);
    CHECK(spisor_make_directories(FRONT_STATE "/processes") == SPISOR_OK);
    runtime_launch_place place = {.environment = cJSON_CreateObject(), .state = FRONT_STATE, .cache = FRONT_STATE};
    cJSON *layers = cJSON_Parse("[{\"hostId\": \"door\", \"language\": \"one\", \"arguments\": [\"ends\"]}]");
    CHECK(cJSON_AddStringToObject(cJSON_GetArrayItem(layers, 0), "executable", program) != NULL);
    launch_session session = {.place = &place, .loader_id = "door", .layers = layers,
                              .holder = runtime_own_process_id(), .pids = cJSON_CreateObject(),
                              .started = cJSON_CreateObject(), .met = cJSON_CreateObject(),
                              .unheld = cJSON_CreateObject(), .left_out = cJSON_CreateObject()};
    cJSON *refusal = NULL;
    double deadline = runtime_clock_milliseconds() + READING_MILLISECONDS;
    CHECK(runtime_form_beside_front(&session, deadline, &refusal) && refusal == NULL);
    CHECK(cJSON_GetArraySize(session.started) == 0);
    CHECK(runtime_form_layers(&session, deadline, &refusal) && refusal == NULL);
    CHECK(cJSON_GetArraySize(session.started) == 1);
    cJSON_Delete(refusal);
    cJSON_Delete(session.left_out);
    cJSON_Delete(session.unheld);
    cJSON_Delete(session.met);
    cJSON_Delete(session.started);
    cJSON_Delete(session.pids);
    cJSON_Delete(layers);
    cJSON_Delete(place.environment);
}

int main(int count, char **arguments) {
    if (count > 1) {
        return 0;
    }
    a_pause_from_the_very_time_read_is_whole();
    a_front_door_that_ended_is_not_started_uncounted(arguments[0]);
    each_end_pauses_longer_until_it_is_given_up(at_failed_launch, RUNTIME_ABSENT_GIVEN_UP, 0, "a launch that failed");
    each_end_pauses_longer_until_it_is_given_up(beside_front, RUNTIME_ABSENT_GIVEN_UP, 0, "a repair");
    each_end_pauses_longer_until_it_is_given_up(with_new_front, RUNTIME_ABSENT_GIVEN_UP, 0, "a new front door");
    /* One that could not start had no run to leave a socket. */
    each_end_pauses_longer_until_it_is_given_up(as_unstartable, RUNTIME_ABSENT_COULD_NOT_START, 1, "no start");
    return check_summary("session_ending_test");
}
