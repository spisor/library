#include "boot_restore.h"

#include "allocation.h"
#include "boot_stub.h"
#include "hosts_lock.h"
#include "set_aside.h"
#include "spisor/file.h"

static spisor_status restore_locked(const char *starter, const char *state) {
    spisor_lock *guard = NULL;
    spisor_status status = runtime_hosts_lock(state, &guard);
    if (status == SPISOR_OK) {
        status = spisor_restore_set_aside(starter);
        spisor_unlock(guard);
    }
    return status;
}

int runtime_restore_starter(const char *cache, const char *state) {
    char *starter = runtime_boot_stub_path(cache);
    spisor_status status = starter == NULL ? SPISOR_OUT_OF_MEMORY : spisor_is_only_set_aside(starter);
    if (status == SPISOR_OK) {
        status = restore_locked(starter, state);
    }
    spisor_memory_release(starter);
    return status != SPISOR_OUT_OF_MEMORY;
}

int runtime_settle_starter(const char *cache) {
    char *starter = runtime_boot_stub_path(cache);
    int settled = starter != NULL && spisor_restore_set_aside(starter) != SPISOR_OUT_OF_MEMORY;
    spisor_file_presence presence = settled ? spisor_probe_file(starter) : SPISOR_FILE_OUT_OF_MEMORY;
    settled = presence != SPISOR_FILE_OUT_OF_MEMORY &&
              (presence != SPISOR_FILE_PRESENT || spisor_remove_set_aside(starter) >= 0);
    spisor_memory_release(starter);
    return settled;
}
