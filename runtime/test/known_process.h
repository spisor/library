#ifndef RUNTIME_TEST_KNOWN_PROCESS_H
#define RUNTIME_TEST_KNOWN_PROCESS_H

/**
 * @file
 * The processes a test knows by an id something else recorded, such as a detached host's. The system gives the id of
 * an ended process on, to any program of the user, so a test ends only what it proves to be the process it met: one
 * running a program of this build, started after the test and at the moment noted when its id was first read.
 */

#include <stdio.h>

#include "check.h"

typedef enum known_end {
    KNOWN_ENDED,
    /** The process met is not running, whoever has its id now. */
    KNOWN_GONE,
    /** Something runs under the id that is not proven to be this build's, and was left alone. */
    KNOWN_NOT_PROVEN,
    /** It stands still, or goes on, as it was told. */
    KNOWN_TOLD
} known_end;

/** Notes who has pid now, as soon as a test reads the id; who was met before under it gives way to this build's alone. */
void meet_process(long pid);

/** Notes that pid was the process that started at `started`, whoever has the id by now. */
void meet_noted_process(long pid, double started);

/** Forgets every process met, each then as good as never met, so that none is ended or held still any more. */
void forget_met_processes(void);

/** Whether the process met under pid still runs; an id never met is judged by the id alone. */
int is_met_running(long pid);

/** Hard-kills the process met under pid when it is proven to be this build's, and waits until it ended. */
known_end end_met_process(long pid);

/**
 * Has the process met under pid stand still, or go on, when it is proven to be this build's, as a hanging program or a
 * sleeping machine's does. One that is not proven is left alone: a program of the user's would never be woken.
 */
known_end hold_met_process(long pid, int still);

/** Hard-kills the process met under pid, failing the test without ending anything when it is not proven. */
static inline void kill_pid(long pid) {
    if (end_met_process(pid) == KNOWN_NOT_PROVEN) {
        fprintf(stderr, "process %ld is not proven to be one this test started, so it was left running\n", pid);
        check_failures++;
    }
}

#endif
