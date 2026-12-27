#ifndef RUNTIME_LOCK_WAIT_H
#define RUNTIME_LOCK_WAIT_H

#include "cJSON.h"
#include "download/cancel.h"
#include "spisor/lock.h"

/** How long somebody who sits in front of the screen waits for a lock before they are told who holds it. */
#define RUNTIME_LOCK_LIMIT_MILLISECONDS 5000

/**
 * How long to wait for locks: until the time `until`, however many are taken with it, and no longer than `is_stopped`, NULL
 * for a wait that nothing ends early, answers 0 for `stop`. *was_held, unless NULL, is set to 1 by every lock that another
 * still held in the end.
 */
typedef struct runtime_lock_wait {
    double until;
    int (*is_stopped)(void *stop);
    void *stop;
    int *was_held;
} runtime_lock_wait;

/** A wait of RUNTIME_LOCK_LIMIT_MILLISECONDS from now on, NULL for no stop. */
runtime_lock_wait runtime_wait_for_locks(download_cancel *stop);

/** Whether wait is neither over nor stopped. */
int runtime_may_wait(const runtime_lock_wait *wait);

/** No wait at all: what another holds is not taken. */
runtime_lock_wait runtime_wait_for_no_lock(int *was_held);

/**
 * spisor_lock_file, noting this process as the holder: SPISOR_NONE, *lock NULL, when wait, NULL for one without an end,
 * is over and another still holds it. A lock that is free is taken whatever wait says.
 *
 * @implNote Asks again and again, since neither system lets a wait for a file lock end after a time on every kind of handle.
 */
spisor_status runtime_take_lock(const char *path, const runtime_lock_wait *wait, spisor_lock **lock);

/** The refusal after SPISOR_NONE, `what` ("the settings folder") being what the lock at path is for; NULL out of memory. */
cJSON *runtime_held_lock_refusal(const char *path, const char *what);

/**
 * What has to hold for a write, asked once the lock is held and before anything is written, since what was so when the
 * call began may have been replaced while it waited. 0 with *refusal set, or with it NULL when memory runs out.
 */
typedef struct runtime_lock_condition {
    int (*is_met)(const void *context, cJSON **refusal);
    const void *context;
} runtime_lock_condition;

/** Whether condition is met; always with NULL. *refusal is NULL unless it says why not. */
int runtime_is_condition_met(const runtime_lock_condition *condition, cJSON **refusal);

#endif
