#ifndef RUNTIME_LOCK_WAIT_H
#define RUNTIME_LOCK_WAIT_H

#include "cJSON.h"
#include "download/cancel.h"
#include "spisor/lock.h"

/** How long somebody who sits in front of the screen waits for a lock before they are told who holds it. */
#define RUNTIME_LOCK_LIMIT_MILLISECONDS 5000

/**
 * How long to wait for locks: until the time `until`, however many are taken with it, and no longer than `stop`, NULL for
 * none, is not stopped.
 */
typedef struct runtime_lock_wait {
    double until;
    download_cancel *stop;
} runtime_lock_wait;

/** A wait of RUNTIME_LOCK_LIMIT_MILLISECONDS from now on. */
runtime_lock_wait runtime_wait_for_locks(download_cancel *stop);

/**
 * spisor_lock_file, noting this process as the holder: SPISOR_NONE, *lock NULL, when wait, NULL for one without an end,
 * is over and another still holds it. A lock that is free is taken whatever wait says.
 *
 * @implNote Asks again and again, since neither system lets a wait for a file lock end after a time on every kind of handle.
 */
spisor_status runtime_take_lock(const char *path, const runtime_lock_wait *wait, spisor_lock **lock);

/** The refusal after SPISOR_NONE, `what` ("the settings folder") being what the lock at path is for; NULL out of memory. */
cJSON *runtime_held_lock_refusal(const char *path, const char *what);

#endif
