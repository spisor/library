#include "entry_leftovers.h"

#include <string.h>

#include "allocation.h"
#include "catalog_text.h"
#include "change_kinds.h"
#include "changes.h"
#include "json_members.h"
#include "registry.h"

#define LEFTOVER_MESSAGE "what a version before put into the entry could not be taken back: "
#define LEFTOVER_FIX "close the programs that use it, then " RUNTIME_REINSTALL_FIX

typedef struct leftovers {
    cJSON *registration;
    double *sequences;
    size_t count;
    runtime_catalog_text message;
} leftovers;

/** Whether path is root or lies beneath it; 0 with *out_of_memory set when memory runs out. */
static int is_within(const char *root, const char *path, int *out_of_memory) {
    size_t length = strlen(root);
    if (path == NULL || strlen(path) < length ||
        (path[length] != 0 && path[length] != '/' && path[length] != '\\')) {
        return 0;
    }
    char *beginning = runtime_catalog_copy_bytes(path, length);
    int within = beginning != NULL && runtime_change_paths_equal(root, beginning);
    *out_of_memory = beginning == NULL;
    spisor_memory_release(beginning);
    return within;
}

static int is_declared(const cJSON *changes, const cJSON *record) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (runtime_change_repeats(record, change)) {
            return 1;
        }
    }
    return 0;
}

static int is_leftover(const char *root, const cJSON *changes, const cJSON *record, int *out_of_memory) {
    return !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed")) &&
           is_within(root, runtime_json_text(record, "path"), out_of_memory) && !is_declared(changes, record);
}

static void free_leftovers(leftovers *found) {
    cJSON_Delete(found->registration);
    spisor_memory_release(found->sequences);
    runtime_catalog_text_discard(&found->message);
}

/** Fills found from the loader's stored record; 0 when memory runs out. The caller frees it either way. */
static int find_leftovers(const char *state, const char *loader, const char *root, const cJSON *changes,
                          leftovers *found) {
    memset(found, 0, sizeof *found);
    runtime_catalog_text_start(&found->message);
    runtime_catalog_text_add(&found->message, LEFTOVER_MESSAGE);
    runtime_registry_answer loaded = runtime_registry_load(state, loader, &found->registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        return loaded != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    }
    const cJSON *records = cJSON_GetObjectItemCaseSensitive(found->registration, "changes");
    found->sequences = spisor_memory_allocate(((size_t)cJSON_GetArraySize(records) + 1) * sizeof *found->sequences);
    int out_of_memory = found->sequences == NULL;
    for (const cJSON *record = records == NULL ? NULL : records->child; record != NULL && !out_of_memory;
         record = record->next) {
        if (is_leftover(root, changes, record, &out_of_memory)) {
            out_of_memory = !runtime_catalog_text_add(&found->message, found->count == 0 ? "" : ", ") ||
                            !runtime_catalog_text_add(&found->message, runtime_json_text(record, "path"));
            found->sequences[found->count++] =
                cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "sequence"));
        }
    }
    return !out_of_memory;
}

/** @implNote What the answer said already, of files from before spisor, is said again by the next entry written. */
static int say_what_stayed(leftovers *stayed, cJSON *answer) {
    char *message = runtime_catalog_text_finish(&stayed->message);
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "message");
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "fix");
    int said = message != NULL && runtime_json_add_text(answer, "message", message) &&
               runtime_json_add_text(answer, "fix", LEFTOVER_FIX);
    spisor_memory_release(message);
    return said;
}

int runtime_take_back_entry_leftovers(const char *state, const char *loader, const char *root, const cJSON *changes,
                                      cJSON *answer) {
    leftovers found;
    int out_of_memory = 0;
    int looked = find_leftovers(state, loader, root, changes, &found);
    int is_done = looked && (found.count == 0 || runtime_changes_reverse_listed_held(state, loader, found.sequences,
                                                                                     found.count, &out_of_memory));
    free_leftovers(&found);
    if (is_done || !looked || out_of_memory) {
        return is_done;
    }
    leftovers stayed;
    int said = find_leftovers(state, loader, root, changes, &stayed) && say_what_stayed(&stayed, answer);
    free_leftovers(&stayed);
    return said;
}
