#include <math.h>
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
const char *host_layer_identity(const cJSON *layer) {
    return cJSON_GetStringValue(layer);
}

runtime_session_place host_session_place(const launch_session *session) {
    runtime_session_place place = {0};
    (void)session;
    return place;
}

int host_is_held_by_others(const launch_session *session) {
    (void)session;
    return 1;
}

int host_end_looked_at(const runtime_layer_look *look) {
    (void)look;
    return 0;
}

double host_process_of(const runtime_layer_look *look) {
    return look->pid;
}

void host_tell_of_leaving(const launch_session *session, const cJSON *layer, const cJSON *record, const char *way_out) {
    (void)session;
    (void)layer;
    (void)record;
    (void)way_out;
}

int host_asks_to_stop(host_wait wait) {
    (void)wait;
    return 0;
}

spisor_lock *host_lock_session(launch_session *session, double deadline, cJSON **refusal) {
    (void)session;
    (void)deadline;
    (void)refusal;
    return NULL;
}

static host_context context;

/** A run whose record was just stamped and then taken away, so a file at it says that it was stamped again. */
static void start_run(own_run *run) {
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_item_version ran = {"spisor-host", "1.0.0"};
    runtime_processes_record_argument argument = SPISOR_INIT(runtime_processes_record_argument);
    runtime_processes_record_answer answer = SPISOR_INIT(runtime_processes_record_answer);
    static char record[1024];
    static char version[] = "1.0.0";
    context.state = SCRATCH_PATH;
    argument.state = context.state;
    argument.host_id = "spisor-host";
    argument.run = &ran;
    argument.run_count = 1;
    CHECK(processes->record_run(processes->context, &argument, &answer, NULL) == SPISOR_OK);
    snprintf(record, sizeof record, "%s", answer.record);
    processes->release_record_answer(processes->context, &answer);
    *run = (own_run){&context, version, record, 0};
    host_stamp_own_run(run);
    CHECK(remove(record) == 0);
}

static int is_stamped_when_due(own_run *run) {
    host_stamp_own_run_when_due(run);
    int is_stamped = spisor_probe_file(run->record) == SPISOR_FILE_PRESENT;
    (void)remove(run->record);
    return is_stamped;
}

static void a_run_is_stamped_every_interval(void) {
    own_run run;
    start_run(&run);
    pass(HOST_OWN_RUN_INTERVAL_MILLISECONDS - 1);
    CHECK(!is_stamped_when_due(&run));
    pass(1);
    CHECK(is_stamped_when_due(&run));
    pass(MOMENT_MILLISECONDS);
    CHECK(!is_stamped_when_due(&run));
}

static void a_run_is_stamped_as_soon_as_the_machine_wakes(void) {
    own_run run;
    start_run(&run);
    pass(MOMENT_MILLISECONDS);
    sleep_for(NIGHT_MILLISECONDS);
    CHECK(is_stamped_when_due(&run));
}

static void a_run_is_stamped_as_soon_as_the_clock_was_set_back(void) {
    own_run run;
    start_run(&run);
    pass(MOMENT_MILLISECONDS);
    wall -= NIGHT_MILLISECONDS;
    CHECK(is_stamped_when_due(&run));
    pass(MOMENT_MILLISECONDS);
    CHECK(!is_stamped_when_due(&run));
}

static runtime_layer_look starting_since(double since) {
    return (runtime_layer_look){LAYER_STARTING, 4711, NULL, 12, since, 0, 0};
}

static void a_layer_that_was_starting_as_the_machine_slept_is_given_its_time(void) {
    launch_session session = {.met = cJSON_CreateObject()};
    runtime_layer_look look = starting_since(wall);
    pass(MOMENT_MILLISECONDS);
    CHECK(!host_is_late(&session, &look));
    sleep_for(NIGHT_MILLISECONDS);
    CHECK(!host_is_late(&session, &look) && !host_is_stuck(&session, &look));
    pass(host_ready_timeout_milliseconds());
    CHECK(host_is_late(&session, &look) && !host_is_stuck(&session, &look));
    pass(6.0 * host_ready_timeout_milliseconds());
    CHECK(host_is_stuck(&session, &look));
    cJSON_Delete(session.met);
}

static void a_layer_that_was_starting_long_before_this_launch_is_stuck_at_once(void) {
    launch_session session = {.met = cJSON_CreateObject()};
    runtime_layer_look look = starting_since(wall - 7.0 * host_ready_timeout_milliseconds());
    CHECK(host_is_stuck(&session, &look));
    cJSON_Delete(session.met);
}

static void a_layer_whose_start_is_to_come_or_unknown_is_timed_from_the_first_look(void) {
    double starts[2] = {wall + NIGHT_MILLISECONDS, NAN};
    for (int index = 0; index < 2; index++) {
        launch_session session = {.met = cJSON_CreateObject()};
        runtime_layer_look look = starting_since(starts[index]);
        CHECK(!host_is_late(&session, &look));
        pass(host_ready_timeout_milliseconds() + 1.0);
        CHECK(host_is_late(&session, &look) && !host_is_stuck(&session, &look));
        cJSON_Delete(session.met);
    }
}

int main(void) {
    a_run_is_stamped_every_interval();
    a_run_is_stamped_as_soon_as_the_machine_wakes();
    a_run_is_stamped_as_soon_as_the_clock_was_set_back();
    a_layer_that_was_starting_as_the_machine_slept_is_given_its_time();
    a_layer_that_was_starting_long_before_this_launch_is_stuck_at_once();
    a_layer_whose_start_is_to_come_or_unknown_is_timed_from_the_first_look();
    return check_summary("sleeping machine");
}
