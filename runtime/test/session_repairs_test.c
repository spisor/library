/** @file What a session's wire record keeps of the layers it lost: their ends, their pauses and where they listen. */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

#include "check.h"
#include "directory_tree.h"
#include "file_times.h"
#include "holders.h"
#include "layer_look.h"
#include "process_alive.h"
#include "processes_ready.h"
#include "run_records.h"
#include "scratch_directory.h"
#include "session_layers.h"
#include "session_repairs.h"
#include "session_windows.h"
#include "spisor/file.h"
#include "thread.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#define LANGUAGE "fixture-two"
#define NOW 1000000.0
#define NEVER_AN_ID 4294967295.0
#define LOOKS 3000
#define UNREAD_FOLDER RUNTIME_SCRATCH_PATH "/unread-record"
/** Far more than a few readings take, and well below a second. */
#define SOON_MILLISECONDS 700
#define LOOKING_MILLISECONDS 10000
/** How long the looks go on until they met the layer both with and without its record. */
#define BOTH_MILLISECONDS 60000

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
    CHECK(runtime_is_repair_kept(wire, LANGUAGE, NOW) &&
          !runtime_is_repair_kept(wire, LANGUAGE, NOW + 5 + RUNTIME_REPAIR_TRUST_MILLISECONDS));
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
    runtime_session_layer starting = {.pid = 42};
    runtime_session_layer gone = {.pid = NAN};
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

/** Where the system tells when a process started, an id alone says nothing, as a stranger may have it since. */
static void a_window_is_noted_only_with_its_start(void) {
    static const char state[] = RUNTIME_SCRATCH_PATH "/session-windows";
    static const char folder[] = RUNTIME_SCRATCH_PATH "/session-windows/wire/loader.windows";
    runtime_session_place place = {state, "loader", "c", NULL};
    double own = (double)current_process_id();
    char left[512];
    start_empty_directory(state);
    CHECK(runtime_process_start(own) > 0);
    CHECK(runtime_note_open_window(&place, NEVER_AN_ID));
    CHECK(runtime_probe_entry(folder) == RUNTIME_ENTRY_MISSING);
    CHECK(runtime_note_open_window(&place, own));
    CHECK(runtime_look_at_noted_windows(&place) == RUNTIME_WINDOWS_OPEN);
    runtime_forget_open_window(&place, own);
    CHECK(runtime_look_at_noted_windows(&place) == RUNTIME_WINDOWS_CLOSED);
    snprintf(left, sizeof left, "%s/%.0f-0", folder, own);
    CHECK(spisor_replace_file(left, (const uint8_t *)"", 0) == SPISOR_OK);
    CHECK(runtime_look_at_noted_windows(&place) == RUNTIME_WINDOWS_CLOSED);
    CHECK(runtime_probe_entry(left) == RUNTIME_ENTRY_MISSING);
    runtime_remove_tree(state);
}

/** A layer that writes and withdraws its first record until it is told to stop, and how often it could not write it. */
typedef struct record_writer {
    const char *state;
    spisor_mutex lock;
    int is_stopped;
    int unwritten;
} record_writer;

static int is_told_to_stop(record_writer *writer) {
    spisor_mutex_lock(&writer->lock);
    int is_stopped = writer->is_stopped;
    spisor_mutex_unlock(&writer->lock);
    return is_stopped;
}

static void tell_to_stop(record_writer *writer) {
    spisor_mutex_lock(&writer->lock);
    writer->is_stopped = 1;
    spisor_mutex_unlock(&writer->lock);
}

static void plan_and_withdraw(void *argument) {
    record_writer *writer = argument;
    double own = (double)current_process_id();
    while (!is_told_to_stop(writer)) {
        cJSON *refusal = NULL;
        runtime_processes_publication planned = {.state = writer->state, .host_id = "layer", .pid = own, .planned = 1};
        writer->unwritten += !runtime_processes_ready(&planned, &refusal);
        cJSON_Delete(refusal);
        runtime_withdraw_ready(writer->state, "layer", own);
    }
}

/** Whether it is worth another look, milliseconds after the first: the layer is to be met with and without its record. */
static int is_to_look_on(int recorded, int unrecorded, double milliseconds) {
    int has_met_both = recorded > 0 && unrecorded > 0;
    return has_met_both ? recorded + unrecorded < LOOKS && milliseconds < LOOKING_MILLISECONDS
                        : milliseconds < BOTH_MILLISECONDS;
}

/** Without its start it could not be ended, and without its time it would be taken for as old as the window. */
static void a_layer_is_known_by_its_start_while_it_writes_its_first_record(double alive_awake) {
    static const char state[] = RUNTIME_SCRATCH_PATH "/first-record";
    char holders[512];
    double own = (double)current_process_id();
    record_writer writer = {.state = state, .lock = SPISOR_MUTEX_INIT};
    runtime_thread thread;
    int unknown = 0;
    int recorded = 0;
    int unrecorded = 0;
    start_empty_directory(state);
    start_empty_directory(RUNTIME_SCRATCH_PATH "/first-record/processes");
    snprintf(holders, sizeof holders,
             "{\"pid\":%.0f,\"aliveAwake\":%.0f,\"checkMilliseconds\":600000,\"holders\":[%.0f],\"started\":%.17g}", own,
             floor(alive_awake), own, runtime_process_start(own));
    CHECK(spisor_replace_file(RUNTIME_SCRATCH_PATH "/first-record/processes/layer.json", (const uint8_t *)holders,
                              strlen(holders)) == SPISOR_OK);
    CHECK(runtime_thread_start(&thread, plan_and_withdraw, &writer));
    double since = runtime_clock_milliseconds();
    while (is_to_look_on(recorded, unrecorded, runtime_clock_milliseconds() - since)) {
        runtime_layer_look look;
        CHECK(runtime_look_at_layer(state, "layer", &look));
        unknown += look.life != LAYER_STARTING || look.started != runtime_process_start(own) || !(look.since >= floor(alive_awake));
        recorded += look.record != NULL;
        unrecorded += look.record == NULL;
        runtime_end_look(&look);
    }
    tell_to_stop(&writer);
    runtime_thread_join(&thread);
    CHECK(recorded > 0 && unrecorded > 0 && writer.unwritten == 0);
    if (unknown > 0) {
        fprintf(stderr, "%d of %d looks did not know the starting layer\n", unknown, recorded + unrecorded);
        check_failures++;
    }
    runtime_remove_tree(state);
}

/** The layer of this process, which said long ago that it runs, in an empty folder of its own. */
static void start_unheard_layer(const char *state, const char *holders_path) {
    char holders[256];
    char folder[1024];
    double own = (double)current_process_id();
    snprintf(folder, sizeof folder, "%s/processes", state);
    start_empty_directory(state);
    start_empty_directory(folder);
    snprintf(holders, sizeof holders, "{\"pid\":%.0f,\"aliveAwake\":1,\"holders\":[%.0f],\"started\":%.17g}", own, own,
             runtime_process_start(own));
    CHECK(spisor_replace_file(holders_path, (const uint8_t *)holders, strlen(holders)) == SPISOR_OK);
}

/** Writes a ready record of this process as if it started at started, and holders that name pid, or none for NULL. */
static void start_left_layer(const char *state, double started, const char *pid) {
    char text[256];
    start_unheard_layer(state, UNREAD_FOLDER "/processes/layer.json");
    snprintf(text, sizeof text, "{\"format\":1,\"pid\":%.0f,\"started\":%.17g,\"publishedAwake\":1}",
             (double)current_process_id(), started);
    CHECK(spisor_replace_file(UNREAD_FOLDER "/processes/layer.ready.json", (const uint8_t *)text, strlen(text)) == SPISOR_OK);
    if (pid == NULL) {
        CHECK(runtime_remove_file_entry(UNREAD_FOLDER "/processes/layer.json") == RUNTIME_ENTRY_DONE);
        return;
    }
    snprintf(text, sizeof text, "{\"format\":1,\"pid\":%s,\"aliveAwake\":1,\"holders\":[]}", pid);
    CHECK(spisor_replace_file(UNREAD_FOLDER "/processes/layer.json", (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

static void expect_left(double started, const char *pid, runtime_layer_life life, int is_last, int is_leaving,
                        const char *label) {
    static const char state[] = UNREAD_FOLDER;
    runtime_layer_look look;
    start_left_layer(state, started, pid);
    CHECK(runtime_look_at_layer(state, "layer", &look));
    if (look.life != life || look.is_last_started != is_last || look.is_leaving != is_leaving) {
        fprintf(stderr, "%s: life %d, last started %d, leaving %d\n", label, (int)look.life, look.is_last_started,
                look.is_leaving);
        check_failures++;
    }
    runtime_end_look(&look);
    runtime_remove_tree(state);
}

/** One that leaves has its holders name nobody first and ends its plugins then, whoever is started after it is named there. */
static void a_layer_nobody_names_is_leaving(void) {
    double started = runtime_process_start((double)current_process_id());
    char own[32];
    snprintf(own, sizeof own, "%.0f", (double)current_process_id());
    expect_left(started, own, LAYER_SILENT, 1, 0, "one its holders name");
    expect_left(started, NULL, LAYER_SILENT, 0, 1, "one that took its holders away");
    expect_left(started, "null", LAYER_SILENT, 0, 1, "one that stepped down");
    expect_left(started, "4194304001", LAYER_SILENT, 0, 0, "one another was started after");
    expect_left(started - 1, NULL, LAYER_ENDED, 0, 1, "one whose id another process got");
}

/** Its stamp is as old as its start until its first turn, and it is ended as silent if that is all that counts. */
static void a_layer_that_just_said_it_is_ready_runs(void) {
    static const char state[] = UNREAD_FOLDER;
    double own = (double)current_process_id();
    double now = floor(runtime_clock_milliseconds());
    const double published[3] = {now, now - 3 * RUNTIME_DEFAULT_CHECK_MILLISECONDS - 1, now + 3600000};
    const runtime_layer_life expected[3] = {LAYER_READY, LAYER_SILENT, LAYER_SILENT};
    for (int index = 0; index < 3; index++) {
        char text[256];
        runtime_layer_look look;
        start_unheard_layer(state, UNREAD_FOLDER "/processes/layer.json");
        snprintf(text, sizeof text, "{\"format\":1,\"pid\":%.0f,\"started\":%.17g,\"publishedAwake\":%.0f}", own,
                 runtime_process_start(own), published[index]);
        CHECK(spisor_replace_file(UNREAD_FOLDER "/processes/layer.ready.json", (const uint8_t *)text, strlen(text)) == SPISOR_OK);
        CHECK(runtime_look_at_layer(state, "layer", &look));
        CHECK(look.life == expected[index]);
        runtime_end_look(&look);
    }
    runtime_remove_tree(state);
}

/** Who started it noted its start, by which it is known all the same. */
static void a_layer_whose_record_cannot_be_read_is_known_by_its_start(void) {
    static const char state[] = UNREAD_FOLDER;
    runtime_layer_look look;
    start_unheard_layer(state, UNREAD_FOLDER "/processes/layer.json");
    start_empty_directory(UNREAD_FOLDER "/processes/layer.ready.json");
    CHECK(runtime_look_at_layer(state, "layer", &look));
    CHECK(look.life == LAYER_STARTING && look.pid == (double)current_process_id() && look.started > 0);
    runtime_end_look(&look);
    runtime_remove_tree(state);
}

/** It does not heal, as after a power cut, and a launch looks many times in the little time it has. */
static void a_broken_record_is_not_waited_for(void) {
    static const char state[] = UNREAD_FOLDER;
    runtime_layer_look look;
    start_unheard_layer(state, UNREAD_FOLDER "/processes/layer.json");
    CHECK(spisor_replace_file(UNREAD_FOLDER "/processes/layer.ready.json", (const uint8_t *)"{", 1) == SPISOR_OK);
    double since = runtime_clock_milliseconds();
    CHECK(runtime_look_at_layer(state, "layer", &look));
    CHECK(runtime_clock_milliseconds() - since < SOON_MILLISECONDS);
    runtime_end_look(&look);
    runtime_remove_tree(state);
}

/** Who closes a window would else take the session for left and end what others use. */
static void a_layer_whose_holders_cannot_be_read_counts_as_held(void) {
    static const char state[] = UNREAD_FOLDER;
    start_empty_directory(state);
    start_empty_directory(UNREAD_FOLDER "/processes");
    CHECK(runtime_is_held_by_others(state, "layer", NAN) == 0);
    start_empty_directory(UNREAD_FOLDER "/processes/layer.json");
    CHECK(runtime_is_held_by_others(state, "layer", NAN) == 1);
    runtime_remove_tree(state);
}

/** A newer version beside this one says who holds the layer in a way this one cannot read. */
static void a_layer_whose_holders_are_of_a_newer_format_counts_as_held(void) {
    static const char state[] = UNREAD_FOLDER;
    char newer[128];
    snprintf(newer, sizeof newer, "{\"format\": 2, \"pid\": %.0f, \"windows\": [{\"pid\": 6}]}", (double)current_process_id());
    runtime_holders_record record;
    start_empty_directory(state);
    start_empty_directory(UNREAD_FOLDER "/processes");
    CHECK(spisor_replace_file(UNREAD_FOLDER "/processes/layer.json", (const uint8_t *)newer, strlen(newer)) == SPISOR_OK);
    CHECK(runtime_is_held_by_others(state, "layer", NAN) == 1);
    CHECK(!runtime_read_holders(UNREAD_FOLDER "/processes/layer.json", &record));
    runtime_free_holders(&record);
    runtime_remove_tree(state);
}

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
    a_window_is_noted_only_with_its_start();
    a_layer_is_known_by_its_start_while_it_writes_its_first_record(runtime_clock_milliseconds());
    a_layer_is_known_by_its_start_while_it_writes_its_first_record(1);
    a_layer_that_just_said_it_is_ready_runs();
    a_layer_whose_record_cannot_be_read_is_known_by_its_start();
    a_layer_nobody_names_is_leaving();
    a_broken_record_is_not_waited_for();
    a_layer_whose_holders_cannot_be_read_counts_as_held();
    a_layer_whose_holders_are_of_a_newer_format_counts_as_held();
    return check_summary("session_repairs_test");
}
