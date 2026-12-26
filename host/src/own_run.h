#ifndef HOST_OWN_RUN_H
#define HOST_OWN_RUN_H

#include "cJSON.h"
#include "host_context.h"

/** How often a long-running command stamps the record of the spisor-host version it runs. */
#define HOST_OWN_RUN_INTERVAL_MILLISECONDS 5000u

/**
 * The run record of the spisor-host version this process runs, or none when it runs from outside the cache, and when it
 * is to be stamped next, on runtime_clock_milliseconds.
 */
typedef struct own_run {
    const host_context *context;
    char *version;
    char *record;
    double stamp_due;
} own_run;

/**
 * Records that this process runs the spisor-host version whose bundle holds its executable, so no sweep
 * takes that version while it runs; nothing when the executable lies outside cache/bundles/spisor-host.
 *
 * @implNote A launch can outlive two updates: the first switches the boot hint away from this version and
 * the second drops it from the references, so only this record keeps it. It must be stamped every
 * HOST_OWN_RUN_INTERVAL_MILLISECONDS, by host_stamp_own_run or host_stamp_own_run_when_due, or the sweep counts it dead
 * after three intervals.
 */
void host_start_own_run(own_run *run, const host_context *context);

/** Whether the version run records is still the one installed; 0 with *refusal saying to start again, or NULL. */
int host_is_own_run_current(const own_run *run, cJSON **refusal);

void host_stamp_own_run(own_run *run);

/** host_stamp_own_run once an interval passed since the last stamp, for one that waits and asks at every look. */
void host_stamp_own_run_when_due(own_run *run);

/** Removes the record, once this process no longer runs anything from the cache. */
void host_finish_own_run(own_run *run);

#endif
