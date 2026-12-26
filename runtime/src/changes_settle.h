#ifndef RUNTIME_CHANGES_SETTLE_H
#define RUNTIME_CHANGES_SETTLE_H

#include "cJSON.h"
#include "changes.h"
#include "entry_leftovers.h"

/**
 * A host's whole entry on its way onto the disk. The caller zeroes it, fills the first four, and holds
 * runtime_hosts_lock from runtime_changes_settle_start to runtime_changes_settle_end. `root` is NULL to sweep nothing.
 */
typedef struct runtime_changes_settling {
    const char *state;
    const char *host;
    const char *root;
    const cJSON *changes;
    runtime_changes_journal journal;
    cJSON *sequences;
    /** Where what the user made of files that were written anew is kept, an array of paths. */
    cJSON *asides;
    /** The settings whose value was replaced, {path, reason} each. */
    cJSON *replaced;
    runtime_entry_leftovers leftovers;
} runtime_changes_settling;

/**
 * Applies every change and finds what only an earlier entry put beneath root, `sequences` then listing the changes
 * recorded now: 1, or 0 with the entry as it was and *refusal set, or NULL when memory ran out.
 */
int runtime_changes_settle_start(runtime_changes_settling *settling, cJSON **refusal);

/**
 * Leaves the entry as runtime_changes_settle_start found it. What the disk does not let be undone stays with its
 * record, for the next settle to put right, and *refusal then names it too; freed and NULL when memory runs out.
 */
void runtime_changes_settle_undo(runtime_changes_settling *settling, cJSON **refusal);

/**
 * Takes back what runtime_changes_settle_start found, after which no undo is left, since a deleted file cannot be
 * given back; `leftovers` then names what stayed and `replaced` whose settings it set. 0 when memory ran out, the
 * rest staying recorded.
 */
int runtime_changes_settle_sweep(runtime_changes_settling *settling);

void runtime_changes_settle_end(runtime_changes_settling *settling);

#endif
