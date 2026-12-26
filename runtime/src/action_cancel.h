#ifndef RUNTIME_ACTION_CANCEL_H
#define RUNTIME_ACTION_CANCEL_H

#include "process_stop.h"
#include "runtime/processes.h"

/** What a caller of the processes service holds of the stop of one run. */
struct runtime_processes_cancel {
    spisor_process_stop stop;
};

/** A new cancel, not yet requested and given to no run; NULL when memory runs out. */
runtime_processes_cancel *runtime_cancel_open(void);

/** Frees a cancel no run holds; nothing for NULL. */
void runtime_cancel_free(runtime_processes_cancel *cancel);

#endif
