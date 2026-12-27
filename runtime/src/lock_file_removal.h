#ifndef RUNTIME_LOCK_FILE_REMOVAL_H
#define RUNTIME_LOCK_FILE_REMOVAL_H

#include "lock_removal.h"

/** Deletes the lock file at path, waiting as runtime_wait_for_locks for whoever holds it, and allocating nothing. */
spisor_lock_removal runtime_remove_lock_file(const spisor_prepared_path *path);

#endif
