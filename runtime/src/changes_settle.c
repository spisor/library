#include "changes_settle.h"

#include <string.h>

#include "allocation.h"
#include "directory_tree.h"
#include "entry_places.h"
#include "json_members.h"
#include "json_service.h"
#include "text_builder.h"

#define LEFT_FIX "fix the cause and write the entry again, which puts these right too"

/** Applies one change, keeping its sequence when it was recorded; 0 with *refusal set, or NULL for memory. */
static int apply_one(runtime_changes_settling *settling, const cJSON *change, cJSON **refusal) {
    runtime_changes_outcome outcome =
        runtime_changes_apply_journaled(settling->state, settling->host, change, &settling->journal);
    int is_applied = outcome.answer == RUNTIME_CHANGES_RECORDED || outcome.answer == RUNTIME_CHANGES_UNNEEDED;
    int is_new = outcome.answer == RUNTIME_CHANGES_RECORDED && outcome.sequence > 0;
    *refusal = is_applied ? NULL : runtime_changes_refusal(&outcome, change);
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

static int begin(runtime_changes_settling *settling, cJSON **refusal) {
    const char *conflict = runtime_entry_conflict(settling->changes);
    if (conflict != NULL) {
        *refusal = runtime_refusal(conflict, RUNTIME_ENTRY_CONFLICT_FIX);
        return 0;
    }
    runtime_changes_outcome outcome =
        runtime_changes_begin(settling->state, settling->host, settling->changes, settling->root,
                              &settling->journal, &settling->named);
    *refusal = runtime_changes_refusal(&outcome, NULL);
    return outcome.answer == RUNTIME_CHANGES_UNNEEDED;
}

/** The place where change puts a file, whether it writes or moves it there; NULL when it makes none. */
static const char *place_of_file(const cJSON *change) {
    const char *aside = runtime_json_text(change, "aside");
    int is_folder = strcmp(runtime_json_text(change, "kind"), "directory") == 0;
    return is_folder ? NULL : aside != NULL ? aside : runtime_entry_place(change);
}

/** Whether a change of the entry before change makes the file that is missing at place; -1 when memory runs out. */
static int is_made_before(const cJSON *changes, const cJSON *change, const char *place) {
    int is_named = 0;
    for (const cJSON *earlier = changes->child; place != NULL && earlier != change; earlier = earlier->next) {
        const char *there = place_of_file(earlier);
        is_named = is_named || (there != NULL && runtime_change_paths_equal(there, place));
    }
    runtime_entry_kind found = is_named ? runtime_probe_entry(place) : RUNTIME_ENTRY_OTHER;
    return found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? -1 : found == RUNTIME_ENTRY_MISSING;
}

/**
 * Looks at change, a copy of a file that is still to be made, as at a file of no content.
 *
 * @implNote Whether a file can be made does not depend on its bytes: one that is there already is in the way of any.
 */
static runtime_changes_outcome look_at_copy(const char *state, const char *host, const cJSON *change) {
    runtime_changes_outcome outcome = {RUNTIME_CHANGES_OUT_OF_MEMORY, 0, "", NULL};
    cJSON *written = cJSON_Duplicate(change, 1);
    cJSON_DeleteItemFromObjectCaseSensitive(written, "source");
    if (written != NULL && cJSON_AddStringToObject(written, "content", "") != NULL) {
        outcome = runtime_changes_look_at(state, host, written);
    }
    cJSON_Delete(written);
    return outcome;
}

/** What a look at change answers once the changes of the entry before it are made. */
static runtime_changes_outcome look_after_earlier(const char *state, const char *host, const cJSON *changes,
                                                  const cJSON *change) {
    runtime_changes_outcome outcome = runtime_changes_look_at(state, host, change);
    if (outcome.answer != RUNTIME_CHANGES_REFUSED) {
        return outcome;
    }
    int is_copy_of_made = is_made_before(changes, change, runtime_json_text(change, "source"));
    int is_made = is_copy_of_made != 0 ? is_copy_of_made : is_made_before(changes, change, runtime_entry_place(change));
    if (is_made < 0) {
        outcome.answer = RUNTIME_CHANGES_OUT_OF_MEMORY;
    } else if (is_copy_of_made) {
        outcome = look_at_copy(state, host, change);
    } else if (is_made) {
        outcome.answer = RUNTIME_CHANGES_UNNEEDED;
    }
    return outcome;
}

int runtime_changes_settle_look(const char *state, const char *host, const char *root, const cJSON *changes,
                                cJSON **refusal) {
    runtime_changes_outcome outcome = runtime_changes_look_at_kinds(state, host, changes, root);
    *refusal = runtime_changes_refusal(&outcome, NULL);
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (outcome.answer != RUNTIME_CHANGES_UNNEEDED) {
            return 0;
        }
        outcome = look_after_earlier(state, host, changes, change);
        if (outcome.answer != RUNTIME_CHANGES_UNNEEDED) {
            *refusal = runtime_changes_refusal(&outcome, change);
        }
    }
    return outcome.answer == RUNTIME_CHANGES_UNNEEDED;
}

int runtime_changes_settle_start(runtime_changes_settling *settling, cJSON **refusal) {
    *refusal = NULL;
    settling->journal.names_links = 1;
    settling->journal.is_asked_for = settling->is_asked_for;
    settling->sequences = cJSON_CreateArray();
    settling->named.asides = cJSON_CreateArray();
    settling->named.told = cJSON_CreateArray();
    int is_started = settling->sequences != NULL && settling->named.asides != NULL && settling->named.told != NULL &&
                     begin(settling, refusal) &&
                     apply_every(settling, refusal) &&
                     (settling->root == NULL ||
                      runtime_find_entry_leftovers(settling->state, settling->host, settling->root, settling->changes,
                                                   &settling->leftovers));
    if (!is_started) {
        runtime_changes_settle_undo(settling, refusal);
    }
    return is_started;
}

/** refusal, freed, saying also which of the entry's files stay written; NULL when memory runs out. */
static cJSON *refusal_naming_the_rest(const runtime_changes_settling *settling, cJSON *refusal) {
    cJSON *left = runtime_changes_left_by(settling->state, settling->host, &settling->journal);
    if (left != NULL && left->child == NULL) {
        cJSON_Delete(left);
        return refusal;
    }
    spisor_text text;
    spisor_text_start(&text);
    spisor_text_add(&text, runtime_json_text(refusal, "message"));
    spisor_text_add(&text, "; what was written before that is taken back but for ");
    const cJSON *path;
    cJSON_ArrayForEach(path, left) {
        spisor_text_add(&text, path == left->child ? "" : ", ");
        spisor_text_add(&text, path->valuestring);
    }
    char *message = spisor_text_finish(&text);
    cJSON *whole = left == NULL || message == NULL || refusal == NULL ? NULL : runtime_refusal(message, LEFT_FIX);
    spisor_memory_release(message);
    cJSON_Delete(left);
    cJSON_Delete(refusal);
    return whole;
}

void runtime_changes_settle_undo(runtime_changes_settling *settling, cJSON **refusal) {
    int out_of_memory = 0;
    if (runtime_changes_take_back(settling->state, settling->host, &settling->journal, &out_of_memory)) {
        return;
    }
    settling->is_left = 1;
    if (out_of_memory) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
    } else if (*refusal != NULL) {
        *refusal = refusal_naming_the_rest(settling, *refusal);
    }
}

int runtime_changes_settle_sweep(runtime_changes_settling *settling) {
    int is_swept = settling->root == NULL ||
                   runtime_take_back_entry_leftovers(settling->state, settling->host, settling->root,
                                                     settling->changes, &settling->leftovers);
    return is_swept && runtime_changes_tell_replaced(settling->state, settling->host, settling->named.told);
}

void runtime_changes_settle_end(runtime_changes_settling *settling) {
    runtime_free_entry_leftovers(&settling->leftovers);
    cJSON_Delete(settling->named.told);
    cJSON_Delete(settling->named.asides);
    cJSON_Delete(settling->sequences);
    runtime_changes_end_journal(&settling->journal);
    memset(settling, 0, sizeof *settling);
}
