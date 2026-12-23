/** @file What a session's wire record keeps of the layers it lost: their ends, their pauses and where they listen. */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdio.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include "check.h"
#include "scratch_directory.h"
#include "session_layers.h"
#include "session_repairs.h"
#include "spisor/file.h"

#define LANGUAGE "fixture-two"
#define NOW 1000000.0

static cJSON *wire_naming(const char *endpoint) {
    cJSON *wire = cJSON_CreateObject();
    cJSON_AddStringToObject(cJSON_AddObjectToObject(wire, "endpoints"), LANGUAGE, endpoint);
    return wire;
}

static int is_left_out(const cJSON *wire) {
    cJSON *left_out = runtime_left_out_layers(wire);
    int found = cJSON_GetObjectItemCaseSensitive(left_out, LANGUAGE) != NULL;
    cJSON_Delete(left_out);
    return found;
}

static void ends_are_counted_within_their_span(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW) == 0);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW) == 1);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW + 10) == 2);
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW + RUNTIME_REPAIR_SPAN_MILLISECONDS) == 1);
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW + RUNTIME_REPAIR_SPAN_MILLISECONDS + 20) == 1);
    CHECK(!is_left_out(wire));
    runtime_forget_layer_ends(wire, LANGUAGE);
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW + RUNTIME_REPAIR_SPAN_MILLISECONDS + 20) == 0);
    cJSON_Delete(wire);
}

/** The tries of one that never serves may lie far apart, each having waited for the front door to be left alone. */
static void misses_are_counted_until_the_layer_serves(void) {
    static const double run = 7;
    cJSON *wire = wire_naming("one");
    for (int missed = 1; missed <= RUNTIME_REPAIR_MOST_ENDS + 1; missed++) {
        double now = NOW + missed * 2 * RUNTIME_REPAIR_SPAN_MILLISECONDS;
        CHECK(runtime_note_layer_missed(wire, LANGUAGE, run, 0, now) == missed);
    }
    CHECK(runtime_forget_layer_missed(wire, LANGUAGE));
    CHECK(runtime_note_layer_missed(wire, LANGUAGE, run, 0, NOW) == 1);
    CHECK(runtime_note_layer_missed(wire, LANGUAGE, run + 1, 0, NOW) == 1);
    cJSON_Delete(wire);
}

static void each_further_end_waits_longer(void) {
    CHECK(runtime_repair_pause(1) == 0 && runtime_repair_probation(1) == 0);
    for (int ends = 1; ends < RUNTIME_REPAIR_MOST_ENDS; ends++) {
        CHECK(runtime_repair_pause(ends + 1) > runtime_repair_pause(ends));
        CHECK(runtime_repair_probation(ends + 1) > runtime_repair_probation(ends));
    }
}

static void a_layer_started_again_joins_with_its_endpoint(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW) == 1);
    CHECK(runtime_set_layer_again(wire, LANGUAGE, "two", "it ended", NOW + 5));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_AGAIN && is_left_out(wire));
    CHECK(runtime_repair_time(wire, LANGUAGE, "due") == NOW + 5);
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "two", "where the new run listens");
    CHECK(!runtime_is_repair_kept(wire, LANGUAGE, NOW));
    CHECK(runtime_set_repair_time(wire, LANGUAGE, "until", NOW + 100));
    CHECK(runtime_is_repair_kept(wire, LANGUAGE, NOW) && !runtime_is_repair_kept(wire, LANGUAGE, NOW + 100));
    CHECK(runtime_set_layer_back(wire, LANGUAGE, 1));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_NONE && !is_left_out(wire));
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "two", "the session listens there now");
    CHECK(isnan(runtime_repair_time(wire, LANGUAGE, "due")));
    CHECK(runtime_layer_ends(wire, LANGUAGE, NOW) == 1);
    cJSON_Delete(wire);
}

static void a_layer_that_stays_away_says_why(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_set_layer_away(wire, LANGUAGE, RUNTIME_ABSENT_COULD_NOT_START, "because"));
    CHECK(runtime_repair_of(wire, LANGUAGE) == RUNTIME_REPAIR_AWAY && is_left_out(wire));
    CHECK(runtime_is_repair_kept(wire, LANGUAGE, NOW));
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(runtime_repair_entry(wire, LANGUAGE), "text")),
               "because", "what the user is told");
    CHECK(runtime_set_layer_back(wire, LANGUAGE, 0));
    check_text(runtime_layer_endpoint(wire, LANGUAGE), "one", "the endpoint the session had for it");
    cJSON_Delete(wire);
}

/** Only the count outlives a session, and that no longer than its span. */
static void a_new_session_knows_the_ends_of_the_one_before(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_note_layer_end(wire, LANGUAGE, NOW) == 1);
    CHECK(runtime_set_noted_run(wire, LANGUAGE, 7));
    CHECK(runtime_set_layer_away(wire, LANGUAGE, RUNTIME_ABSENT_COULD_NOT_START, "because"));
    CHECK(runtime_note_layer_end(wire, "long-ago", NOW - RUNTIME_REPAIR_SPAN_MILLISECONDS) == 1);
    CHECK(runtime_keep_only_ends(wire, NOW + 1));
    CHECK(!is_left_out(wire) && runtime_layer_ends(wire, LANGUAGE, NOW + 1) == 1);
    CHECK(runtime_noted_run(wire, LANGUAGE) == 7);
    CHECK(runtime_repair_entry(wire, "long-ago") == NULL);
    cJSON_Delete(wire);
}

static void another_build_is_told_from_the_one_before(void) {
    cJSON *wire = wire_naming("one");
    CHECK(runtime_is_other_build(wire, LANGUAGE, "first") == 0);
    CHECK(runtime_is_other_build(wire, LANGUAGE, "first") == 0);
    CHECK(runtime_is_other_build(wire, LANGUAGE, NULL) == 0);
    CHECK(runtime_is_other_build(wire, LANGUAGE, "second") == 1);
    CHECK(runtime_is_other_build(wire, LANGUAGE, "second") == 0);
    cJSON_Delete(wire);
}

/** Taken for a stranger, it would be left listening where nobody connects. */
static void a_layer_that_wrote_no_record_yet_belongs_while_it_runs(void) {
    cJSON *wire = wire_naming("one");
    const cJSON *endpoints = cJSON_GetObjectItemCaseSensitive(wire, "endpoints");
    runtime_session_layer starting = {42, NULL};
    runtime_session_layer gone = {NAN, NULL};
    CHECK(runtime_is_layer_whole(&starting, LANGUAGE, endpoints));
    CHECK(!runtime_is_layer_whole(&gone, LANGUAGE, endpoints));
    cJSON_Delete(wire);
}

#if defined(_WIN32)

static void what_an_ended_run_left_goes_with_its_endpoint(void) {
    fputs("what_an_ended_run_left_goes_with_its_endpoint: a pipe leaves no file\n", stderr);
}

#else

typedef struct left_socket {
    char endpoint[1100];
    char lock[1200];
} left_socket;

static left_socket leave_socket(const char *folder, int number) {
    left_socket left;
    snprintf(left.endpoint, sizeof left.endpoint, "%s/%016d.sock", folder, number);
    snprintf(left.lock, sizeof left.lock, "%s.lock", left.endpoint);
    CHECK(spisor_replace_file(left.endpoint, (const uint8_t *)"", 0) == SPISOR_OK);
    CHECK(spisor_replace_file(left.lock, (const uint8_t *)"", 0) == SPISOR_OK);
    return left;
}

static int stands(const left_socket *left) {
    return spisor_probe_file(left->endpoint) == SPISOR_FILE_PRESENT &&
           spisor_probe_file(left->lock) == SPISOR_FILE_PRESENT;
}

static int is_removed(const left_socket *left) {
    return spisor_probe_file(left->endpoint) == SPISOR_FILE_MISSING &&
           spisor_probe_file(left->lock) == SPISOR_FILE_MISSING;
}

static void what_an_ended_run_left_goes_with_its_endpoint(void) {
    char folder[1024];
    snprintf(folder, sizeof folder, "%s/repairs", RUNTIME_SCRATCH_PATH);
    start_empty_directory(folder);
    CHECK(chmod(folder, 0700) == 0);
    left_socket first = leave_socket(folder, 1);
    left_socket second = leave_socket(folder, 2);
    left_socket third = leave_socket(folder, 3);
    left_socket fourth = leave_socket(folder, 4);
    cJSON *wire = wire_naming(first.endpoint);
    CHECK(runtime_set_layer_again(wire, LANGUAGE, second.endpoint, "it ended", NOW));
    CHECK(runtime_set_layer_again(wire, LANGUAGE, third.endpoint, "it ended", NOW));
    CHECK(is_removed(&second) && stands(&third));
    CHECK(runtime_set_layer_back(wire, LANGUAGE, 1));
    CHECK(is_removed(&first) && stands(&third));
    CHECK(runtime_set_layer_again(wire, LANGUAGE, fourth.endpoint, "it ended", NOW));
    CHECK(runtime_set_layer_away(wire, LANGUAGE, RUNTIME_ABSENT_COULD_NOT_START, "because"));
    CHECK(is_removed(&fourth) && stands(&third));
    cJSON_Delete(wire);
}

#endif

int main(void) {
    ends_are_counted_within_their_span();
    misses_are_counted_until_the_layer_serves();
    each_further_end_waits_longer();
    a_layer_started_again_joins_with_its_endpoint();
    a_layer_that_stays_away_says_why();
    a_new_session_knows_the_ends_of_the_one_before();
    another_build_is_told_from_the_one_before();
    a_layer_that_wrote_no_record_yet_belongs_while_it_runs();
    what_an_ended_run_left_goes_with_its_endpoint();
    return check_summary("session_repairs_test");
}
