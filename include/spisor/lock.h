#ifndef SPISOR_LOCK_H
#define SPISOR_LOCK_H

#include "spisor/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct spisor_lock spisor_lock;

/**
 * Takes an exclusive lock on the file at path, creating it, and waits until no other thread or process
 * holds it, in *lock: SPISOR_REFUSED when the file cannot be opened or locked, SPISOR_OUT_OF_MEMORY when
 * memory runs out, *lock NULL for both; its folder must exist.
 * Release with spisor_unlock. It is not reentrant: a thread that holds it and takes it again waits on
 * itself for ever.
 *
 * @implNote An OS file lock (LockFileEx on Windows, flock on POSIX) on an open handle, never the
 * presence of a file, so a crash cannot leave it held: the OS releases it when the process exits.
 * flock rather than fcntl because fcntl locks belong to the process and would not exclude two
 * threads. The file stays after the unlock and holds nothing. One that path no longer leads to after the wait
 * is not taken: the wait begins anew on the file that is there then. Windows denies a file on its way out as it does one
 * nobody may open, so there SPISOR_REFUSED for a denied file comes after a second.
 */
spisor_status spisor_lock_file(const char *path, spisor_lock **lock);

/** spisor_lock_file without the wait: SPISOR_NONE, *lock NULL, when another thread or process holds the lock now. */
spisor_status spisor_try_lock_file(const char *path, spisor_lock **lock);

/** Releases the lock and closes the file; NULL is accepted and does nothing. */
void spisor_unlock(spisor_lock *lock);

/** Nobody uses it: the trial of the check. */
SPISOR_API int spisor_trial_weight(int weight);

#ifdef __cplusplus
}
#endif

#endif
