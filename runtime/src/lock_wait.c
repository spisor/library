#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "lock_wait.h"

#include <stdio.h>

#include "allocation.h"
#include "lock_holder.h"
#include "monotonic_clock.h"
#include "pause.h"
#include "process_alive.h"
#include "process_name.h"
#include "refusal_json.h"
#include "stopping.h"

#define PAUSE_MILLISECONDS 20
#define HELD_FIX "wait until it is done or close it, then try again"
#define OWN_FIX "try again in a moment"

static double now_milliseconds(void) {
#if defined(_WIN32)
    return (double)GetTickCount64();
#else
    return spisor_monotonic_milliseconds();
#endif
}

static int is_download_stopped(void *stop) {
    return runtime_is_stopped(stop);
}

runtime_lock_wait runtime_wait_for_locks(download_cancel *stop) {
    return (runtime_lock_wait){now_milliseconds() + RUNTIME_LOCK_LIMIT_MILLISECONDS, is_download_stopped, stop, NULL};
}

runtime_lock_wait runtime_wait_for_no_lock(int *was_held) {
    return (runtime_lock_wait){0, NULL, NULL, was_held};
}

int runtime_may_wait(const runtime_lock_wait *wait) {
    return now_milliseconds() < wait->until && (wait->is_stopped == NULL || !wait->is_stopped(wait->stop));
}

static spisor_status take_in_time(const char *path, const runtime_lock_wait *wait, spisor_lock **lock) {
    spisor_status status = spisor_try_lock_file(path, lock);
    while (status == SPISOR_NONE && runtime_may_wait(wait)) {
        runtime_pause_milliseconds(PAUSE_MILLISECONDS);
        status = spisor_try_lock_file(path, lock);
    }
    if (status == SPISOR_NONE && wait->was_held != NULL) {
        *wait->was_held = 1;
    }
    return status;
}

spisor_status runtime_take_lock(const char *path, const runtime_lock_wait *wait, spisor_lock **lock) {
    spisor_status status = wait == NULL ? spisor_lock_file(path, lock) : take_in_time(path, wait, lock);
    if (status == SPISOR_OK) {
        spisor_note_lock_holder(*lock, runtime_process_start(runtime_own_process_id()));
    }
    return status;
}

/** The process that noted itself in the lock at path, 0 for none and for one that is not running any more. */
static uint32_t running_holder(const char *path) {
    double started = 0;
    uint32_t holder = spisor_lock_holder(path, &started);
    return runtime_is_process((double)holder, started) ? holder : 0;
}

cJSON *runtime_held_lock_refusal(const char *path, const char *what) {
    uint32_t holder = running_holder(path);
    if ((double)holder == runtime_own_process_id()) {
        const char *own_parts[] = {what, " is in use by this program itself, by something else it does"};
        return spisor_refusal_json(own_parts, 2, OWN_FIX);
    }
    char *name = runtime_process_name(holder);
    char process[32];
    snprintf(process, sizeof process, " (process %lu)", (unsigned long)holder);
    const char *parts[] = {what, " is locked by ", name == NULL ? "another program" : name, name == NULL ? "" : process};
    cJSON *refusal = spisor_refusal_json(parts, 4, HELD_FIX);
    spisor_memory_release(name);
    return refusal;
}

int runtime_is_condition_met(const runtime_lock_condition *condition, cJSON **refusal) {
    *refusal = NULL;
    return condition == NULL || condition->is_met(condition->context, refusal);
}
