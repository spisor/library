#include "hosts_lock.h"
#include "allocation.h"

#include "json_service.h"

int runtime_hosts_lock_within(const char *state, const runtime_lock_wait *wait, spisor_lock **guard, cJSON **refusal) {
    char *path;
    spisor_status status = runtime_hosts_lock_path(state, &path);
    *guard = NULL;
    if (status == SPISOR_OK) {
        status = runtime_take_lock(path, wait, guard);
    }
    if (status == SPISOR_NONE) {
        *refusal = runtime_held_lock_refusal(path, "the registry of what is installed");
    } else if (status == SPISOR_REFUSED) {
        *refusal = runtime_refusal("the registry lock under the state folder could not be taken",
                                   "check that SPISOR_STATE names a writable folder, then try again");
    }
    spisor_memory_release(path);
    return status == SPISOR_OK;
}
