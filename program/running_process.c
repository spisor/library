#include "running_process.h"

#include "process_alive.h"

double spisor_program_process_start(double id) {
    return runtime_process_start(id);
}

int spisor_program_process_still_runs(double id, double started) {
    return runtime_may_be_process(id, started);
}
