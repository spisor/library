#ifndef RUNTIME_PROCESS_ALIVE_H
#define RUNTIME_PROCESS_ALIVE_H

/**
 * Whether a process with this id is running, as Node's process.kill(pid, 0) tells it: a process this
 * one may not signal still counts as alive.
 *
 * @implNote An id that is not a whole number above zero is never alive, where Node would signal a
 * process group for zero or a negative id. On Linux and macOS one that ended but was never reaped is not alive either,
 * where Node says it is: a detached host's parent is init, and a container often runs a program as init that reaps
 * nothing.
 */
int runtime_process_is_alive(double pid);

/**
 * When the running process pid started, in a count of the system's own that never changes while it runs
 * and, where that begins anew with each boot, says which boot: with pid it
 * says who a process is, where the id alone is given on once its process ended. 0 when none runs or it cannot be told.
 */
double runtime_process_start(double pid);

/** The id of this very process. */
double runtime_own_process_id(void);

/** Whether pid still runs as the process that started at `started`; never for a start that is not known. */
int runtime_is_process(double pid, double started);

/**
 * Whether pid runs and is not known to be another process than the one that started at `started`, 0 for not known: one
 * whose start cannot be read at the moment counts as that one, so nothing ends under it.
 */
int runtime_may_be_process(double pid, double started);

/**
 * Ends the process pid hard when it is the one that started at `started`; 1 when it was told to end. `started` is one
 * the process wrote in its own record, or the start that made it answered, never one looked up by pid to end it.
 *
 * Whoever ends a process has one of these proofs: of a layer, `started` of its own ready record, else `started` of
 * its holders file, written by who started it while it held it; of its own child, the handle, or that it was not reaped
 * yet; of a group, a member of it that was not reaped yet. Without one it is left alone.
 *
 * @implNote Checked and ended through one handle on Windows and Linux, so an id given on in between ends nothing. macOS
 * has no such handle; there the two stand next to each other, and an id comes round only after all others were used.
 */
int runtime_end_process(double pid, double started);

#endif
