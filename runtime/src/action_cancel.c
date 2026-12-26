#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "action_cancel.h"
#include "allocation.h"

#include "thread.h"

#if !defined(_WIN32)
#include <signal.h>
#endif

struct runtime_processes_cancel {
    spisor_mutex lock;
    int requested;
    int entered;
    int attached;
    int stopped;
    runtime_process_group group;
};

/** @implNote ERROR_CANCELLED names why the job's processes ended, which their exit codes then say. */
static void stop_group(runtime_process_group group) {
#if defined(_WIN32)
    TerminateJobObject(group, RUNTIME_CANCELLED_EXIT_CODE);
#else
    kill(-group, SIGKILL);
#endif
}

/** Stops the attached group once the cancel is requested; called with the lock held. */
static void stop_if_requested(runtime_processes_cancel *cancel) {
    if (cancel->requested && cancel->attached && !cancel->stopped) {
        stop_group(cancel->group);
        cancel->stopped = 1;
    }
}

runtime_processes_cancel *runtime_cancel_open(void) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    runtime_processes_cancel *cancel = spisor_memory_allocate_zeroed(1, sizeof *cancel);
    if (cancel != NULL) {
        cancel->lock = unlocked;
    }
    return cancel;
}

void runtime_cancel_request(runtime_processes_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    cancel->requested = 1;
    stop_if_requested(cancel);
    spisor_mutex_unlock(&cancel->lock);
}

int runtime_cancel_is_requested(runtime_processes_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    int is_requested = cancel->requested;
    spisor_mutex_unlock(&cancel->lock);
    return is_requested;
}

void runtime_cancel_free(runtime_processes_cancel *cancel) {
    spisor_memory_release(cancel);
}

int runtime_cancel_enter(runtime_processes_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    int entered = !cancel->entered;
    cancel->entered = 1;
    cancel->stopped = entered ? 0 : cancel->stopped;
    spisor_mutex_unlock(&cancel->lock);
    return entered;
}

void runtime_cancel_attach(runtime_processes_cancel *cancel, runtime_process_group group) {
    spisor_mutex_lock(&cancel->lock);
    cancel->group = group;
    cancel->attached = 1;
    stop_if_requested(cancel);
    spisor_mutex_unlock(&cancel->lock);
}

int runtime_cancel_detach(runtime_processes_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    int stopped = cancel->attached && cancel->stopped;
    cancel->attached = 0;
    spisor_mutex_unlock(&cancel->lock);
    return stopped;
}

void runtime_cancel_leave(runtime_processes_cancel *cancel) {
    spisor_mutex_lock(&cancel->lock);
    cancel->entered = 0;
    cancel->attached = 0;
    spisor_mutex_unlock(&cancel->lock);
}
