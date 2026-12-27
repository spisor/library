#ifndef RUNTIME_HOST_RUN_LEAVING_H
#define RUNTIME_HOST_RUN_LEAVING_H

#include "host_run.h"

/**
 * @file
 * The time a SERVE run has to leave once it ended or its program was asked to stop, so that no layer stays for ever
 * with its port and memory because one of its plugins does not end. Nobody needs to wait for it: the clock runs on a
 * thread of its own, whatever holds the program's threads, and ends the process.
 */

/**
 * Hears from now on what asks the program to stop, for a run of mode that is about to start; 0 when such a run is given
 * no time to leave. One is followed by runtime_run_may_leave, or by runtime_run_did_not_start when no run came of it.
 */
int runtime_run_will_leave(uint32_t mode, int in_process);

void runtime_run_did_not_start(void);

/**
 * Has the run, which just started and for which runtime_run_will_leave answered 1, end within RUNTIME_LEAVING_MILLISECONDS once it begins to leave or one of the
 * platform's terminate signals asks its program to stop (stop_signals.h), whichever comes first. A process whose run
 * has not left by then ends with RUNTIME_HOST_EXIT_FAILED: the loader's log says which plugin has not left, and the
 * run takes its ready record, its run record and what it listened at with it, as one that left does, so that nobody
 * takes it for crashed. What of that takes over a second is left undone. A sleep of the machine does not count.
 * No time is given to an ACTION run, whose action may take long, to one inside an application's process, whose end would
 * be the application's, or where no thread can start, which leaves it to the next launch.
 */
void runtime_run_may_leave(runtime_host_run *run);

/**
 * The run just ended, so its time to leave runs, unless it does already.
 *
 * @implNote Only a run that ended is given a time, which a holder that joins before that prevents and one that joins
 * later cannot undo, as the program was told to stop.
 */
void runtime_run_begins_to_leave(runtime_host_run *run);

/** Takes the time from a run whose plugins left, before it is freed. */
void runtime_run_has_left(runtime_host_run *run);

#endif
