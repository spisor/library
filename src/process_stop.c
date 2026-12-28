#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "process_stop.h"

#include <string.h>

#if defined(_WIN32)
#include "windows_job.h"
#else
#include <signal.h>
#endif

/** @implNote ERROR_CANCELLED names why the job's processes ended. */
int spisor_process_stop_exit_code(void) {
#if defined(_WIN32)
    return ERROR_CANCELLED;
#else
    return 128 + SIGKILL;
#endif
}

static void stop_group(spisor_process_group group) {
#if defined(_WIN32)
    spisor_windows_job_stop(group, (UINT)spisor_process_stop_exit_code());
#else
    kill(-group, SIGKILL);
#endif
}

/** Stops the attached group once the stop is requested; called with the lock held. */
static void stop_if_requested(spisor_process_stop *stop) {
    if (stop->requested && stop->attached && !stop->stopped) {
        stop_group(stop->group);
        stop->stopped = 1;
    }
}

void spisor_process_stop_prepare(spisor_process_stop *stop) {
    static const spisor_mutex unlocked = SPISOR_MUTEX_INIT;
    memset(stop, 0, sizeof *stop);
    stop->lock = unlocked;
}

void spisor_process_stop_request(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    stop->requested = 1;
    stop_if_requested(stop);
    spisor_mutex_unlock(&stop->lock);
}

int spisor_process_stop_is_requested(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    int is_requested = stop->requested;
    spisor_mutex_unlock(&stop->lock);
    return is_requested;
}

int spisor_process_stop_has_stopped(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    int has_stopped = stop->attached && stop->stopped;
    spisor_mutex_unlock(&stop->lock);
    return has_stopped;
}

int spisor_process_stop_enter(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    int entered = !stop->entered;
    stop->entered = 1;
    stop->stopped = entered ? 0 : stop->stopped;
    spisor_mutex_unlock(&stop->lock);
    return entered;
}

void spisor_process_stop_attach(spisor_process_stop *stop, spisor_process_group group) {
    spisor_mutex_lock(&stop->lock);
    stop->group = group;
    stop->attached = 1;
    stop_if_requested(stop);
    spisor_mutex_unlock(&stop->lock);
}

int spisor_process_stop_detach(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    int stopped = stop->attached && stop->stopped;
    stop->attached = 0;
    spisor_mutex_unlock(&stop->lock);
    return stopped;
}

void spisor_process_stop_leave(spisor_process_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    stop->entered = 0;
    stop->attached = 0;
    spisor_mutex_unlock(&stop->lock);
}
