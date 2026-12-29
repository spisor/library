#ifndef SPISOR_PROCESS_STOP_H
#define SPISOR_PROCESS_STOP_H

#include "spisor/mutex.h"

#if !defined(_WIN32)
#include <sys/types.h>
#endif

/** What one run's child and all its descendants belong to: a spisor_windows_job on Windows, a process group elsewhere. */
#if defined(_WIN32)
typedef void *spisor_process_group;
#else
typedef pid_t spisor_process_group;
#endif

/** A request to stop a run, made from any thread, before or while it runs. */
typedef struct spisor_process_stop {
    spisor_mutex lock;
    int requested;
    int entered;
    int attached;
    int stopped;
    spisor_process_group group;
} spisor_process_stop;

/** Makes stop one that is not yet requested and given to no run. */
void spisor_process_stop_prepare(spisor_process_stop *stop);

/**
 * Requests the stop, which stays requested: the group of the run holding it is stopped before this returns, and a
 * run given it later stops its group as soon as it has one. Safe from any thread.
 */
void spisor_process_stop_request(spisor_process_stop *stop);

/** Whether the stop is requested. Safe from any thread. */
int spisor_process_stop_is_requested(spisor_process_stop *stop);

/** Whether the group of the run holding it was stopped, which does not say that it has ended. Safe from any thread. */
int spisor_process_stop_has_stopped(spisor_process_stop *stop);

/** What the child of a run that was stopped exits with. */
int spisor_process_stop_exit_code(void);

/** Gives the stop to one run; 0 when another run holds it, since a stop ends one run at a time. */
int spisor_process_stop_enter(spisor_process_stop *stop);

/** The run's group, stopped at once when the stop is already requested and the run's group was not stopped yet. */
void spisor_process_stop_attach(spisor_process_stop *stop, spisor_process_group group);

/**
 * Takes the group back before the run may let go of it (reaps its child or closes its job), so no request reaches a
 * group id that may name another: whether the stop has stopped the run's group, 0 or 1. The run may attach it again
 * while its child runs.
 */
int spisor_process_stop_detach(spisor_process_stop *stop);

/** Ends the run's hold on the stop, which another run may then be given. */
void spisor_process_stop_leave(spisor_process_stop *stop);

#endif
