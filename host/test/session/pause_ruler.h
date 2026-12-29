#ifndef HOST_TEST_PAUSE_RULER_H
#define HOST_TEST_PAUSE_RULER_H

#include "check.h"
#include "pause.h"
#include "thread.h"

#define RULER_PAUSE_MILLISECONDS 200
#define RULER_MOST_PAUSES 1000

/**
 * Makes one fixed pause after another beside what a test times, so that a time can be judged by how long the machine
 * took for the pauses meanwhile.
 */
typedef struct pause_ruler {
    runtime_thread thread;
    volatile int is_over;
    int pauses;
    /** When each pause began, and behind the last one when that ended. */
    double marks[RULER_MOST_PAUSES + 1];
} pause_ruler;

static void make_pauses(void *argument) {
    pause_ruler *ruler = argument;
    while (!ruler->is_over && ruler->pauses < RULER_MOST_PAUSES) {
        runtime_pause_milliseconds(RULER_PAUSE_MILLISECONDS);
        ruler->marks[++ruler->pauses] = runtime_now_milliseconds();
    }
}

static void start_ruler(pause_ruler *ruler) {
    ruler->is_over = 0;
    ruler->pauses = 0;
    ruler->marks[0] = runtime_now_milliseconds();
    CHECK(runtime_thread_start(&ruler->thread, make_pauses, ruler));
}

static void stop_ruler(pause_ruler *ruler) {
    ruler->is_over = 1;
    runtime_thread_join(&ruler->thread);
}

/**
 * How many times as long as asked the pauses of a stopped ruler took that lasted at some time between since and until,
 * 1 at least.
 *
 * @implNote Their mean and not the longest, so one that was late forgives no more than the time it was late by.
 */
static double slowness_between(const pause_ruler *ruler, double since, double until) {
    int first = 0;
    int last = ruler->pauses;
    while (first + 1 < last && ruler->marks[first + 1] <= since) {
        first++;
    }
    while (last - 1 > first && ruler->marks[last - 1] >= until) {
        last--;
    }
    double taken = ruler->marks[last] - ruler->marks[first];
    double asked = (double)(last - first) * RULER_PAUSE_MILLISECONDS;
    return taken > asked ? taken / asked : 1;
}

#endif
