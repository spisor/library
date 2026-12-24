#ifndef RUNTIME_READY_ENTRIES_H
#define RUNTIME_READY_ENTRIES_H

#include "cJSON.h"

/**
 * @file
 * What a user can pick instead of typing an action's inputs: an action's `ready`, {"file", "input"}, names a JSON file beside
 * the manifest whose `ready` lists the entries, and the input that takes the picked one's `id`. An entry holds `id`, `label`,
 * and in `input` what the action's other inputs are, in `record` what the record its `setting` adds holds beside them;
 * CONTENT.md says what an interface shows of the rest.
 */

/**
 * Reads the file of each action of `description`, the manifest at `manifest`, into its `ready` as `entries`; 1, or 0 with
 * *refusal naming the file and what is wrong with it, or with it NULL when memory runs out. A `ready` that is none is passed
 * over, since runtime_are_actions refuses it.
 */
int runtime_read_ready_entries(cJSON *description, const char *manifest, cJSON **refusal);

/** The entry `input` picks for the action, borrowed from the description; NULL when it picks none. */
const cJSON *runtime_picked_entry(const cJSON *description, const char *action, const cJSON *input);

/**
 * Adds to `input` each input the picked entry has and it has not; 1, or 0 with *refusal set when it picks one there is none
 * of, or with it NULL when memory runs out.
 */
int runtime_fill_from_entry(const cJSON *description, const char *action, cJSON *input, cJSON **refusal);

/** {action, id, label, said?} of every entry of the description, for a catalog; NULL when memory runs out. */
cJSON *runtime_ready_list(const cJSON *description);

#endif
