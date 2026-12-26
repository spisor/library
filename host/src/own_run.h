#ifndef HOST_OWN_RUN_H
#define HOST_OWN_RUN_H

#include "cJSON.h"
#include "host_context.h"
#include "session_caller.h"
#include "thread.h"

/**
 * The run record of the version of the program `id` this process runs, or none when it runs from outside the cache, whom
 * it says what is wrong with that, and the thread that stamps it. It stays where it is until it is finished.
 */
typedef struct own_run {
    const host_context *context;
    const host_caller *caller;
    const char *id;
    char *version;
    char *record;
    int is_stamped;
    int is_over;
    spisor_mutex mutex;
    runtime_condition wake;
    runtime_thread thread;
} own_run;

/**
 * Records that this process runs the version of the program id whose bundle holds its executable, so no sweep
 * takes that version while it runs, and has a thread stamp the record until host_finish_own_run; nothing when the executable lies outside cache/bundles/<id>.
 *
 * @implNote A launch can outlive two updates: the first switches the boot hint away from this version and
 * the second drops it from the references, so only this record keeps it. The sweep counts one dead that was not
 * stamped for three intervals, which any wait of the program may take, so no wait has to think of it.
 */
void host_start_own_run(own_run *run, const host_context *context, const host_caller *caller, const char *id);

/** Whether the version run records is still the one installed; 0 with *refusal saying to start again, or NULL. */
int host_is_own_run_current(const own_run *run, cJSON **refusal);

/** Ends the thread and removes the record, once this process no longer runs anything from the cache. */
void host_finish_own_run(own_run *run);

#endif
