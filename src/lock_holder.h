#ifndef SPISOR_LOCK_HOLDER_H
#define SPISOR_LOCK_HOLDER_H

#include <stdint.h>

#include "spisor/lock.h"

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

#endif
