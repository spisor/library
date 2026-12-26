#include "unfinished.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "json_members.h"
#include "json_service.h"

#define APPLICATIONS "applications"
#define APPROVED_COMMANDS "approvedCommands"
#define CACHE_FIX "check that SPISOR_CACHE names a writable folder, then run spisor-host update"

static const char *const HOST_ROWS[] = {RUNTIME_UNFINISHED_LOADERS, RUNTIME_UNFINISHED_BACKGROUND,
                                        RUNTIME_UNFINISHED_NATIVE_HOSTS};
#define HOST_ROW_KINDS (sizeof HOST_ROWS / sizeof HOST_ROWS[0])

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int names_host_rows(const char *name) {
    for (size_t index = 0; index < HOST_ROW_KINDS; index++) {
        if (strcmp(name, HOST_ROWS[index]) == 0) {
            return 1;
        }
    }
    return 0;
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

static int has_same_versions(const cJSON *set, const cJSON *acted_on) {
    const cJSON *item;
    cJSON_ArrayForEach(item, member(set, "items")) {
        if (!is_same_version(set, acted_on, item->string)) {
            return 0;
        }
    }
    cJSON_ArrayForEach(item, member(acted_on, "items")) {
        if (runtime_active_version(set, item->string) == NULL) {
            return 0;
        }
    }
    return 1;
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

static int settle_rows(cJSON *set, cJSON *unfinished, const cJSON *acted_on, const cJSON *done_rows) {
    const cJSON *row;
    cJSON_ArrayForEach(row, done_rows) {
        const char *id = runtime_json_text(row, "id");
        cJSON *rows = member(unfinished, done_rows->string);
        if (is_same_version(set, acted_on, id)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(rows, row_of(rows, id)));
        } else if (!put_back_row(unfinished, done_rows->string, row)) {
            return 0;
        }
    }
    return 1;
}

static int settle_own_host(cJSON *set, cJSON *unfinished, const cJSON *acted_on) {
    if (has_same_versions(set, acted_on)) {
        cJSON_DeleteItemFromObjectCaseSensitive(unfinished, RUNTIME_UNFINISHED_OWN_HOST);
        return 1;
    }
    return member(unfinished, RUNTIME_UNFINISHED_OWN_HOST) != NULL ||
           cJSON_AddTrueToObject(unfinished, RUNTIME_UNFINISHED_OWN_HOST) != NULL;
}

static int settle_part(cJSON *set, cJSON *unfinished, const cJSON *acted_on, const cJSON *part) {
    if (names_host_rows(part->string)) {
        return settle_rows(set, unfinished, acted_on, part);
    }
    if (strcmp(part->string, RUNTIME_UNFINISHED_OWN_HOST) == 0) {
        return settle_own_host(set, unfinished, acted_on);
    }
    if (cJSON_Compare(member(unfinished, part->string), part, 1)) {
        cJSON_DeleteItemFromObjectCaseSensitive(unfinished, part->string);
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

int runtime_take_out_done(cJSON *set, const cJSON *acted_on, const cJSON *done) {
    cJSON *unfinished = member(set, RUNTIME_UNFINISHED);
    unfinished = unfinished != NULL ? unfinished : cJSON_AddObjectToObject(set, RUNTIME_UNFINISHED);
    const cJSON *part;
    if (unfinished == NULL) {
        return 0;
    }
    cJSON_ArrayForEach(part, done) {
        if (!settle_part(set, unfinished, acted_on, part)) {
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

int runtime_finish_native_row_held(const char *cache, const char *id, const char *version, cJSON **refusal) {
    int out_of_memory = 0;
    char *problem = NULL;
    *refusal = NULL;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *rows = member(member(set, RUNTIME_UNFINISHED), RUNTIME_UNFINISHED_NATIVE_HOSTS);
    cJSON *row = row_of(rows, id);
    const char *active = runtime_active_version(set, id);
    int is_done = !out_of_memory;
    if (is_done && row != NULL && active != NULL && strcmp(active, version) == 0) {
        cJSON_Delete(cJSON_DetachItemViaPointer(rows, row));
        drop_emptied(set);
        is_done = runtime_replace_active_set(cache, set, &problem);
    }
    cJSON_Delete(set);
    *refusal = problem == NULL ? NULL : runtime_refusal(problem, CACHE_FIX);
    spisor_memory_release(problem);
    return is_done;
}

const cJSON *runtime_unfinished_approvals(const cJSON *set) {
    return member(member(set, RUNTIME_UNFINISHED), APPROVED_COMMANDS);
}
