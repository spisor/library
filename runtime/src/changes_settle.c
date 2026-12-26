#include "changes_settle.h"

#include <string.h>

#include "allocation.h"
#include "entry_places.h"
#include "json_members.h"
#include "json_service.h"
#include "text_builder.h"

#define ANOTHER_KIND_FIX "take another path for it in the entry, or remove the host first and install it again"
#define LEFT_FIX "fix the cause and write the entry again, which puts these right too"

/** What to do about the file or folder of change, as it is recorded, that reason names; NULL when it names none. */
static char *fix_naming_the_place(const char *reason, const cJSON *change) {
    static const char *const PLACES[][3] = {{"path", "repair ", ", or move it away, then try again"},
                                            {"file", "repair ", ", or move it away, then try again"},
                                            {"source", "restore ", ", then try again"}};
    for (size_t index = 0; index < sizeof PLACES / sizeof *PLACES; index++) {
        const char *place = runtime_json_text(change, PLACES[index][0]);
        if (place != NULL && strstr(reason, place) != NULL) {
            const char *parts[3] = {PLACES[index][1], place, PLACES[index][2]};
            return spisor_joined_text(parts, 3);
        }
    }
    return NULL;
}

/** Why change could not be made, the fix naming what is to be repaired; NULL when memory runs out. */
static cJSON *refusal_of(const runtime_changes_outcome *outcome, const cJSON *change) {
    cJSON *normal = outcome->answer == RUNTIME_CHANGES_OUT_OF_MEMORY ? NULL : runtime_change_normalized(change);
    char *fix = fix_naming_the_place(outcome->reason, normal);
    cJSON *refusal = fix == NULL ? runtime_changes_refusal(outcome) : runtime_refusal(outcome->reason, fix);
    spisor_memory_release(fix);
    cJSON_Delete(normal);
    return refusal;
}

/** Applies one change, keeping its sequence when it was recorded; 0 with *refusal set, or NULL for memory. */
static int apply_one(runtime_changes_settling *settling, const cJSON *change, cJSON **refusal) {
    runtime_changes_outcome outcome =
        runtime_changes_apply_journaled(settling->state, settling->host, change, &settling->journal);
    int is_applied = outcome.answer == RUNTIME_CHANGES_RECORDED || outcome.answer == RUNTIME_CHANGES_UNNEEDED;
    int is_new = outcome.answer == RUNTIME_CHANGES_RECORDED && outcome.sequence > 0;
    *refusal = is_applied ? NULL : refusal_of(&outcome, change);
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
    *refusal = outcome.answer == RUNTIME_CHANGES_REFUSED && settling->journal.begun
                   ? runtime_refusal(outcome.reason, ANOTHER_KIND_FIX)
                   : runtime_changes_refusal(&outcome);
    return outcome.answer == RUNTIME_CHANGES_UNNEEDED;
}

int runtime_changes_settle_start(runtime_changes_settling *settling, cJSON **refusal) {
    *refusal = NULL;
    settling->journal.names_links = 1;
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
