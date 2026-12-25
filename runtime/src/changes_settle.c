#include "changes_settle.h"

#include <string.h>

/** Applies one change, keeping its sequence when it was recorded; 0 with *refusal set, or NULL for memory. */
static int apply_one(runtime_changes_settling *settling, const cJSON *change, cJSON **refusal) {
    runtime_changes_outcome outcome =
        runtime_changes_apply_journaled(settling->state, settling->host, change, &settling->journal);
    int is_applied = outcome.answer == RUNTIME_CHANGES_RECORDED || outcome.answer == RUNTIME_CHANGES_UNNEEDED;
    int is_new = outcome.answer == RUNTIME_CHANGES_RECORDED && outcome.sequence > 0;
    *refusal = is_applied ? NULL : runtime_changes_refusal(&outcome);
    return is_applied &&
           (!is_new || cJSON_AddItemToArray(settling->sequences, cJSON_CreateNumber((double)outcome.sequence)));
}

static int apply_every(runtime_changes_settling *settling, cJSON **refusal) {
    const cJSON *change;
    cJSON_ArrayForEach(change, settling->changes) {
        if (!apply_one(settling, change, refusal)) {
            return 0;
        }
    }
    return 1;
}

int runtime_changes_settle_start(runtime_changes_settling *settling, cJSON **refusal) {
    *refusal = NULL;
    settling->sequences = cJSON_CreateArray();
    int is_started = settling->sequences != NULL && apply_every(settling, refusal) &&
                     (settling->root == NULL ||
                      runtime_find_entry_leftovers(settling->state, settling->host, settling->root, settling->changes,
                                                   &settling->leftovers));
    if (!is_started) {
        runtime_changes_settle_undo(settling, refusal);
    }
    return is_started;
}

void runtime_changes_settle_undo(runtime_changes_settling *settling, cJSON **refusal) {
    int out_of_memory = 0;
    if (!runtime_changes_take_back(settling->state, settling->host, &settling->journal, &out_of_memory) &&
        out_of_memory) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
    }
}

int runtime_changes_settle_sweep(runtime_changes_settling *settling) {
    return settling->root == NULL ||
           runtime_take_back_entry_leftovers(settling->state, settling->host, settling->root, settling->changes,
                                             &settling->leftovers);
}

void runtime_changes_settle_end(runtime_changes_settling *settling) {
    runtime_free_entry_leftovers(&settling->leftovers);
    cJSON_Delete(settling->sequences);
    runtime_changes_end_journal(&settling->journal);
    memset(settling, 0, sizeof *settling);
}
