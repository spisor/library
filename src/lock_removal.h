#ifndef SPISOR_LOCK_REMOVAL_H
#define SPISOR_LOCK_REMOVAL_H

#include "prepared_undo.h"

typedef enum spisor_lock_removal {
    /** None is left; there may have been none. */
    SPISOR_LOCK_REMOVED,
    /** Another holds it now, or the caller does. */
    SPISOR_LOCK_HELD,
    /** It holds something other than the note of a holder, which no lock file does, so it was left. */
    SPISOR_LOCK_NOT_EMPTY,
    /** A link stands there, which is no lock file and leads to one another may hold, so it was left. */
    SPISOR_LOCK_IS_LINK,
    SPISOR_LOCK_NOT_REMOVED
} spisor_lock_removal;

/**
 * Deletes the lock file at the prepared path unless another holds it now, allocating nothing.
 *
 * @implNote The only safe way to delete one: deleted without its lock, a holder keeps the file that is gone, and the
 * next writer makes and locks another beside it. Whoever waited meanwhile sees the deletion in spisor_lock_file.
 */
spisor_lock_removal spisor_try_remove_lock_file(const spisor_prepared_path *prepared);

#endif
