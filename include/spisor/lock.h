#ifndef SPISOR_LOCK_H
#define SPISOR_LOCK_H

#include <stdint.h>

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
 * threads. The file stays after the unlock and holds nothing.
 */
spisor_status spisor_lock_file(const char *path, spisor_lock **lock);

/** spisor_lock_file without the wait: SPISOR_NONE, *lock NULL, when another thread or process holds the lock now. */
spisor_status spisor_try_lock_file(const char *path, spisor_lock **lock);

/**
 * Writes into the lock's file that this process holds it, for spisor_lock_holder, until it is released, and when the
 * process started, in whatever count the caller has of it, 0 for not known. For a lock file that holds nothing of its own,
 * since what stands in it is lost; what cannot be written is left unsaid.
 */
void spisor_note_lock_holder(spisor_lock *lock, double started);

/**
 * The id of the process that noted itself as the holder of the lock on the file at path, 0 when none did, and in *started
 * the start it noted. Only worth something right after spisor_try_lock_file answered SPISOR_NONE, and when the process of
 * that id did start then: one that crashed leaves its note, under which another program may hold the lock now.
 */
uint32_t spisor_lock_holder(const char *path, double *started);

/** Releases the lock and closes the file; NULL is accepted and does nothing. */
void spisor_unlock(spisor_lock *lock);

#ifdef __cplusplus
}
#endif

#endif
