#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "lock_file_removal.h"

#include "lock_wait.h"
#include "pause.h"

#define PAUSE_MILLISECONDS 20

spisor_lock_removal runtime_remove_lock_file(const spisor_prepared_path *path) {
    const runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    spisor_lock_removal removal = spisor_try_remove_lock_file(path);
    while (removal == SPISOR_LOCK_HELD && runtime_may_wait(&wait)) {
        runtime_pause_milliseconds(PAUSE_MILLISECONDS);
        removal = spisor_try_remove_lock_file(path);
    }
    return removal;
}
