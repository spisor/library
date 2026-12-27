#ifndef RUNTIME_LOCK_WAIT_H
#define RUNTIME_LOCK_WAIT_H

#include "cJSON.h"
#include "lock_removal.h"
#include "spisor/lock.h"

/**
 * spisor_lock_file with a limit of 10 seconds: SPISOR_NONE, *guard NULL, when another holds the lock for longer. For a
 * lock waited on while the registry lock or a launch lock is held, which must not keep every other host waiting too.
 */
spisor_status runtime_await_lock(const char *path, spisor_lock **guard);

/** Deletes the lock file at path, waiting as long for whoever holds it, and allocating nothing. */
spisor_lock_removal runtime_remove_lock_file(const spisor_prepared_path *path);

/** What a caller is told whose settings another program kept locked at path; NULL when memory runs out. */
cJSON *runtime_lock_held_refusal(const char *path);

#endif
