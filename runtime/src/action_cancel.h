#ifndef RUNTIME_ACTION_CANCEL_H
#define RUNTIME_ACTION_CANCEL_H

#if defined(_WIN32)
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#endif

#include "runtime/processes.h"

/** What one run's child and all its descendants belong to: a job object on Windows, a process group elsewhere. */
#if defined(_WIN32)
typedef HANDLE runtime_process_group;
#else
typedef pid_t runtime_process_group;
#endif

/** What a run that was cancelled exits with. */
#if defined(_WIN32)
#define RUNTIME_CANCELLED_EXIT_CODE ERROR_CANCELLED
#else
#define RUNTIME_CANCELLED_EXIT_CODE (128 + SIGKILL)
#endif

/** A new cancel, not yet requested and given to no run; NULL when memory runs out. */
runtime_processes_cancel *runtime_cancel_open(void);

/**
 * Requests the cancel, which stays requested: the group of the run holding it is stopped before this returns, and a
 * run given it later stops its group as soon as it has one. Safe from any thread.
 */
void runtime_cancel_request(runtime_processes_cancel *cancel);

/** Whether the cancel is requested. Safe from any thread. */
int runtime_cancel_is_requested(runtime_processes_cancel *cancel);

/** Frees a cancel no run holds. */
void runtime_cancel_free(runtime_processes_cancel *cancel);

/** Gives the cancel to one run; 0 when another run holds it, since a cancel stops one run at a time. */
int runtime_cancel_enter(runtime_processes_cancel *cancel);

/** The run's group, stopped at once when the cancel is already requested and the run's group was not stopped yet. */
void runtime_cancel_attach(runtime_processes_cancel *cancel, runtime_process_group group);

/**
 * Takes the group back before the run may let go of it (reaps its child or closes its job), so no request reaches a
 * group id that may name another: whether the cancel has stopped the run's group, 0 or 1. The run may attach it again
 * while its child runs.
 */
int runtime_cancel_detach(runtime_processes_cancel *cancel);

/** Ends the run's hold on the cancel, which another run may then be given. */
void runtime_cancel_leave(runtime_processes_cancel *cancel);

#endif
