#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "run_stamper.h"

#include "check.h"
#include "pause.h"

/**
 * @file
 * What a machine that sleeps, or a clock that is set, does to a run record's stamps. The stamper is built for this test
 * with clocks it sets. Whether the one waits are timed on goes on in a sleep differs per system, so both are tried.
 */

#define NIGHT_MILLISECONDS (8 * 3600000.0)
#define LONGEST_TURNS 3000
#define SOME_LOOKS_MILLISECONDS 1200

static spisor_mutex guard = SPISOR_MUTEX_INIT;
static double wall = 1750000000000.0;
static double awake = 5000000.0;
static int sleep_counts = 0;
static int stamps = 0;

double set_wall_milliseconds(void);
double set_awake_milliseconds(void);

double set_wall_milliseconds(void) {
    spisor_mutex_lock(&guard);
    double now = wall;
    spisor_mutex_unlock(&guard);
    return now;
}

double set_awake_milliseconds(void) {
    spisor_mutex_lock(&guard);
    double now = awake;
    spisor_mutex_unlock(&guard);
    return now;
}

static void move_wall(double milliseconds) {
    spisor_mutex_lock(&guard);
    wall += milliseconds;
    awake += sleep_counts && milliseconds > 0 ? milliseconds : 0;
    spisor_mutex_unlock(&guard);
}

static void count_stamp(void *context) {
    spisor_mutex_lock(&guard);
    ++*(int *)context;
    spisor_mutex_unlock(&guard);
}

static int stamps_so_far(void) {
    spisor_mutex_lock(&guard);
    int counted = stamps;
    spisor_mutex_unlock(&guard);
    return counted;
}

static int comes_to(int expected) {
    for (int turn = 0; turn < LONGEST_TURNS && stamps_so_far() < expected; turn++) {
        runtime_pause_milliseconds(20);
    }
    return stamps_so_far() == expected;
}

static void stamps_once_an_interval_passed_however_it_did(void) {
    runtime_run_stamper stamper;
    stamps = 0;
    CHECK(runtime_start_stamping(&stamper, count_stamp, &stamps));
    move_wall(4000);
    runtime_pause_milliseconds(SOME_LOOKS_MILLISECONDS);
    CHECK(stamps_so_far() == 0);
    move_wall(1000);
    CHECK(comes_to(1));
    move_wall(NIGHT_MILLISECONDS);
    CHECK(comes_to(2));
    move_wall(-2 * NIGHT_MILLISECONDS);
    CHECK(comes_to(3));
    runtime_pause_milliseconds(SOME_LOOKS_MILLISECONDS);
    CHECK(stamps_so_far() == 3);
    runtime_end_stamping(&stamper);
    move_wall(NIGHT_MILLISECONDS);
    runtime_pause_milliseconds(SOME_LOOKS_MILLISECONDS);
    CHECK(stamps_so_far() == 3);
    runtime_end_stamping(&stamper);
}

int main(void) {
    stamps_once_an_interval_passed_however_it_did();
    sleep_counts = 1;
    stamps_once_an_interval_passed_however_it_did();
    return check_summary("run_stamper_test");
}
