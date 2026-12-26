#include "action_cancel.h"

#include "allocation.h"

runtime_processes_cancel *runtime_cancel_open(void) {
    runtime_processes_cancel *cancel = spisor_memory_allocate(sizeof *cancel);
    if (cancel != NULL) {
        spisor_process_stop_prepare(&cancel->stop);
    }
    return cancel;
}

void runtime_cancel_free(runtime_processes_cancel *cancel) {
    spisor_memory_release(cancel);
}
