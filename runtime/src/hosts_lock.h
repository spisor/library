#ifndef RUNTIME_HOSTS_LOCK_H
#define RUNTIME_HOSTS_LOCK_H

#include "cJSON.h"
#include "lock_wait.h"
#include "spisor/lock.h"

/**
 * Takes the one lock every read-modify-write of a registration under state/hosts, of a host's
 * references under state/bundles, and the cache sweep hold, waiting until no other thread or process
 * holds it, and creates state/hosts/.lock when it is missing, in *guard: SPISOR_REFUSED when the lock
 * file cannot be made, opened or locked, SPISOR_OUT_OF_MEMORY when memory runs out, *guard NULL for both.
 * Release with spisor_unlock. Hold it around one check-act-store step, or around the changes of
 * one call a runtime_changes_journal can take back (a command, an entry), never around
 * an unbounded operation: no install or download is ever done while it is held. An install holds the
 * versions it is about to store first (install_holds.h), so a sweep keeps them while their files arrive
 * unlocked; installing never makes a start or a registration wait.
 *
 * It is not reentrant: a thread that holds it and takes it again waits on itself for ever. So code
 * holding it never calls a json function that takes it (cache.sweep, registry.register, the updates
 * functions); it calls the internal step instead, runtime_cache_sweep_versions for a sweep, and
 * runtime_registry_load and runtime_registry_store, which do not take it themselves.
 *
 * @implNote The lock itself is spisor_lock_file; this only names the file, and registry.list ignores it
 * because it does not end in .json.
 */
spisor_status runtime_hosts_lock(const char *state, spisor_lock **guard);

/** The lock file of runtime_hosts_lock in *path, its folder made; the status as there. */
spisor_status runtime_hosts_lock_path(const char *state, char **path);

/** runtime_hosts_lock for as long as wait says: 1, or 0 with *refusal naming who holds it, or with it NULL out of memory. */
int runtime_hosts_lock_within(const char *state, const runtime_lock_wait *wait, spisor_lock **guard, cJSON **refusal);

/**
 * What has to hold for a write, asked once the lock is held and before anything is written, since what was so when the
 * call began may have been replaced while it waited. 0 with *refusal set, or with it NULL when memory runs out.
 */
typedef struct runtime_lock_condition {
    int (*is_met)(const void *context, cJSON **refusal);
    const void *context;
} runtime_lock_condition;

/** Whether condition is met; always with NULL. *refusal is NULL unless it says why not. */
int runtime_is_condition_met(const runtime_lock_condition *condition, cJSON **refusal);

#endif
