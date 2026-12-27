#include <stdio.h>
#include <string.h>

#include "check.h"
#include "opening_stop.h"
#include "own_run.h"
#include "ready_timeout.h"
#include "runtime/processes.h"
#include "session_forming.h"
#include "session_hanging.h"
#include "spisor/file.h"

/**
 * @file
 * What a machine that sleeps does to a launch, whose files are built for this test with clocks it sets: the wall clock
 * goes on in the sleep and the one waits are timed on stands still.
 */

#define NIGHT_MILLISECONDS (8 * 3600000.0)
#define MOMENT_MILLISECONDS 100.0

static double wall = 1750000000000.0;
static double awake = 5000000.0;

double set_wall_milliseconds(void) {
    return wall;
}

double set_awake_milliseconds(void) {
    return awake;
}

static void pass(double milliseconds) {
    wall += milliseconds;
    awake += milliseconds;
}

static void sleep_for(double milliseconds) {
    wall += milliseconds;
}

/* The rest of the host is not built with these clocks, so what a look asks of it stands here. */
const char *runtime_layer_identity(const cJSON *layer) {
    return cJSON_GetStringValue(layer);
}

runtime_session_place runtime_place_of_session(const launch_session *session) {
    runtime_session_place place = {0};
    (void)session;
    return place;
}

int runtime_is_held_by_others(const launch_session *session) {
    (void)session;
    return 1;
}

int runtime_end_looked_at(const runtime_layer_look *look) {
    (void)look;
    return 0;
}

double runtime_process_of(const runtime_layer_look *look) {
    return look->pid;
}

void runtime_tell_of_leaving(const launch_session *session, const cJSON *layer, const cJSON *record, const char *way_out) {
    (void)session;
    (void)layer;
    (void)record;
    (void)way_out;
}

int runtime_asks_to_stop(runtime_wait wait) {
    (void)wait;
    return 0;
}

spisor_lock *runtime_lock_session(launch_session *session, double deadline, cJSON **refusal) {
    (void)session;
    (void)deadline;
    (void)refusal;
    return NULL;
}

static runtime_layer_look starting_since(double since) {
    return (runtime_layer_look){LAYER_STARTING, 4711, NULL, 12, since, 0, 0};
}

static void a_layer_that_was_starting_as_the_machine_slept_is_given_its_time(void) {
    runtime_layer_look look = starting_since(awake);
    pass(MOMENT_MILLISECONDS);
    CHECK(!runtime_is_late(&look));
    sleep_for(NIGHT_MILLISECONDS);
    CHECK(!runtime_is_late(&look) && !runtime_is_stuck(&look));
    pass(runtime_ready_timeout_milliseconds());
    CHECK(runtime_is_late(&look) && !runtime_is_stuck(&look));
    pass(6.0 * runtime_ready_timeout_milliseconds());
    CHECK(runtime_is_stuck(&look));
}

static void a_layer_that_was_starting_long_before_this_launch_is_stuck_at_once(void) {
    runtime_layer_look look = starting_since(awake - 7.0 * runtime_ready_timeout_milliseconds());
    CHECK(runtime_is_stuck(&look));
}

int main(void) {
    a_run_is_stamped_every_interval();
    a_run_is_stamped_as_soon_as_the_machine_wakes();
    a_run_is_stamped_as_soon_as_the_clock_was_set_back();
    a_layer_that_was_starting_as_the_machine_slept_is_given_its_time();
    a_layer_that_was_starting_long_before_this_launch_is_stuck_at_once();
    return check_summary("sleeping machine");
}
