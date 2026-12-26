#ifndef PROGRAM_RUNNING_PROCESS_H
#define PROGRAM_RUNNING_PROCESS_H

/** @file Whether a process that is no child of this one still runs, for a program that serves an application it did not start. */

/**
 * When the running process id started, in a count of the system's own that never changes while it runs; 0 when none runs
 * or the system does not tell. Kept from the first look on, it tells the process from a later one that got its id.
 */
double spisor_program_process_start(double id);

/**
 * Whether process id still runs and is not known to be another than the one that started at `started`, 0 where that is
 * not known. One that ended counts as ended though nobody has reaped it, and one this process may not signal as running.
 */
int spisor_program_process_still_runs(double id, double started);

#endif
