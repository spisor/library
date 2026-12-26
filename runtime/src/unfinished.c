#include "unfinished.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "json_members.h"
#include "json_service.h"

#define APPLICATIONS "applications"
#define APPROVED_COMMANDS "approvedCommands"
#define LOCK_MESSAGE "the registry lock under the state place could not be taken"
#define LOCK_FIX "check that the hosts directory under the state place can be written"
#define CACHE_FIX "check that SPISOR_CACHE names a writable folder, then run spisor-host update"

static const char *const HOST_ROWS[] = {RUNTIME_UNFINISHED_LOADERS, RUNTIME_UNFINISHED_BACKGROUND,
                                        RUNTIME_UNFINISHED_NATIVE_HOSTS};
#define HOST_ROW_KINDS (sizeof HOST_ROWS / sizeof HOST_ROWS[0])

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static cJSON *row_of(const cJSON *rows, const char *id) {
    cJSON *row;
    cJSON_ArrayForEach(row, rows) {
        const char *named = runtime_json_text(row, "id");
        if (named != NULL && strcmp(named, id) == 0) {
            return row;
        }
    }
    return NULL;
}

static int is_same_version(const cJSON *left, const cJSON *right, const char *id) {
    const char *here = runtime_active_version(left, id);
    const char *there = runtime_active_version(right, id);
    return here == NULL || (there != NULL && strcmp(here, there) == 0);
}

static int put_back_row(cJSON *unfinished, const char *kind, const cJSON *row) {
    cJSON *rows = member(unfinished, kind);
    rows = rows != NULL ? rows : cJSON_AddArrayToObject(unfinished, kind);
    if (rows == NULL || row_of(rows, runtime_json_text(row, "id")) != NULL) {
        return rows != NULL;
    }
    cJSON *copy = cJSON_Duplicate(row, 1);
    if (copy == NULL || !cJSON_AddItemToArray(rows, copy)) {
        cJSON_Delete(copy);
        return 0;
    }
    return 1;
}

/** Whether a host of that kind writes nothing over a newer version, so that nothing it did has to be done again. */
static int refuses_when_overtaken(const char *kind) {
    return strcmp(kind, RUNTIME_UNFINISHED_NATIVE_HOSTS) == 0;
}

static int settle_rows(cJSON *set, cJSON *unfinished, const cJSON *acted_on, const cJSON *done_rows) {
    const cJSON *row;
    cJSON_ArrayForEach(row, done_rows) {
        const char *id = runtime_json_text(row, "id");
        cJSON *rows = member(unfinished, done_rows->string);
        if (is_same_version(set, acted_on, id)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(rows, row_of(rows, id)));
        } else if (!refuses_when_overtaken(done_rows->string) &&
                   !put_back_row(unfinished, done_rows->string, row)) {
            return 0;
        }
    }
    return 1;
}

/** Drops the lists that hold no row, then what hosts register with once none is left, then unfinished itself. */
static void drop_emptied(cJSON *set) {
    cJSON *unfinished = member(set, RUNTIME_UNFINISHED);
    int has_rows = 0;
    for (size_t index = 0; index < HOST_ROW_KINDS; index++) {
        if (cJSON_GetArraySize(member(unfinished, HOST_ROWS[index])) == 0) {
            cJSON_DeleteItemFromObjectCaseSensitive(unfinished, HOST_ROWS[index]);
        } else {
            has_rows = 1;
        }
    }
    if (!has_rows) {
        cJSON_DeleteItemFromObjectCaseSensitive(unfinished, APPLICATIONS);
        cJSON_DeleteItemFromObjectCaseSensitive(unfinished, APPROVED_COMMANDS);
    }
    if (unfinished != NULL && unfinished->child == NULL) {
        cJSON_DeleteItemFromObjectCaseSensitive(set, RUNTIME_UNFINISHED);
    }
}

void runtime_take_out_part(cJSON *set, const char *part) {
    cJSON_DeleteItemFromObjectCaseSensitive(member(set, RUNTIME_UNFINISHED), part);
    drop_emptied(set);
}

int runtime_take_out_done(cJSON *set, const cJSON *acted_on, const cJSON *done) {
    cJSON *unfinished = member(set, RUNTIME_UNFINISHED);
    unfinished = unfinished != NULL ? unfinished : cJSON_AddObjectToObject(set, RUNTIME_UNFINISHED);
    const cJSON *part;
    if (unfinished == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(part, done) {
        if (!settle_rows(set, unfinished, acted_on, part)) {
            return 0;
        }
    }
    drop_emptied(set);
    return 1;
}

int runtime_is_host_unfinished(const cJSON *set, const char *id) {
    for (size_t index = 0; index < HOST_ROW_KINDS; index++) {
        if (row_of(member(member(set, RUNTIME_UNFINISHED), HOST_ROWS[index]), id) != NULL) {
            return 1;
        }
    }
    return 0;
}

int runtime_finish_native_row_held(const char *cache, const char *id, cJSON **refusal) {
    int out_of_memory = 0;
    char *problem = NULL;
    *refusal = NULL;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *rows = member(member(set, RUNTIME_UNFINISHED), RUNTIME_UNFINISHED_NATIVE_HOSTS);
    cJSON *row = row_of(rows, id);
    int is_done = !out_of_memory;
    if (is_done && row != NULL) {
        cJSON_Delete(cJSON_DetachItemViaPointer(rows, row));
        drop_emptied(set);
        is_done = runtime_replace_active_set(cache, set, &problem);
    }
    cJSON_Delete(set);
    *refusal = problem == NULL ? NULL : runtime_refusal(problem, CACHE_FIX);
    spisor_memory_release(problem);
    return is_done;
}

/** Adds the row of the native host id to set, which has none; 0 when memory runs out. */
static int add_native_row(cJSON *set, const char *id) {
    cJSON *unfinished = member(set, RUNTIME_UNFINISHED);
    unfinished = unfinished != NULL ? unfinished : cJSON_AddObjectToObject(set, RUNTIME_UNFINISHED);
    cJSON *row = unfinished == NULL ? NULL : cJSON_CreateObject();
    int added = row != NULL && cJSON_AddStringToObject(row, "id", id) != NULL &&
                put_back_row(unfinished, RUNTIME_UNFINISHED_NATIVE_HOSTS, row);
    cJSON_Delete(row);
    return added;
}

static int note_native_row_held(const char *cache, const char *id, const runtime_lock_condition *condition,
                                cJSON **refusal) {
    int out_of_memory = 0;
    char *problem = NULL;
    if (!runtime_is_condition_met(condition, refusal)) {
        return 0;
    }
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    int is_noted = !out_of_memory &&
                   (runtime_is_host_unfinished(set, id) ||
                    (add_native_row(set, id) && runtime_replace_active_set(cache, set, &problem)));
    cJSON_Delete(set);
    *refusal = problem == NULL ? NULL : runtime_refusal(problem, CACHE_FIX);
    spisor_memory_release(problem);
    return is_noted;
}

int runtime_note_native_row(const char *state, const char *cache, const char *id,
                            const runtime_lock_condition *condition, cJSON **refusal) {
    spisor_lock *guard = NULL;
    *refusal = NULL;
    spisor_status locked = runtime_hosts_lock(state, &guard);
    if (locked != SPISOR_OK) {
        *refusal = locked == SPISOR_OUT_OF_MEMORY ? NULL : runtime_refusal(LOCK_MESSAGE, LOCK_FIX);
        return 0;
    }
    int is_noted = note_native_row_held(cache, id, condition, refusal);
    spisor_unlock(guard);
    return is_noted;
}

const cJSON *runtime_unfinished_approvals(const cJSON *set) {
    return member(member(set, RUNTIME_UNFINISHED), APPROVED_COMMANDS);
}
