#include "entry_leftovers.h"

#include <string.h>

#include "allocation.h"
#include "change_kinds.h"
#include "changes.h"
#include "entry_places.h"
#include "json_members.h"
#include "path_separator.h"
#include "host_path.h"
#include "registry.h"
#include "spisor/file.h"
#include "text_builder.h"
#include "text_copy.h"

/** Whether path is root or lies beneath it; 0 with *out_of_memory set when memory runs out. */
static int is_within(const char *root, const char *path, int *out_of_memory) {
    size_t length = strlen(root);
    if (path == NULL || strlen(path) < length ||
        (path[length] != 0 && path[length] != '/' && path[length] != '\\')) {
        return 0;
    }
    char *beginning = spisor_copy_bytes(path, length);
    int within = beginning != NULL && runtime_change_paths_equal(root, beginning);
    *out_of_memory = beginning == NULL;
    spisor_memory_release(beginning);
    return within;
}

/** Whether path or a folder above it is a link, up to place, which is not asked; 0 with *out_of_memory set. */
static int is_through_a_link(const char *place, const char *path, int *out_of_memory) {
    char *part = spisor_copy_text(path);
    size_t length = strlen(path);
    int linked = 0;
    *out_of_memory = part == NULL;
    while (!*out_of_memory && !linked && length > strlen(place)) {
        part[length] = 0;
        linked = spisor_is_link(part, out_of_memory);
        while (length > strlen(place) && !spisor_is_host_separator(part[length - 1])) {
            length--;
        }
        length -= length > strlen(place);
    }
    spisor_memory_release(part);
    return linked && !*out_of_memory;
}

/** Whether one of paths lies at or beneath folder; 0 with *out_of_memory set when memory runs out. */
static int holds_one_of(const char *folder, const cJSON *paths, int *out_of_memory) {
    const cJSON *path;
    cJSON_ArrayForEach(path, paths) {
        if (is_within(folder, path->valuestring, out_of_memory) || *out_of_memory) {
            return !*out_of_memory;
        }
    }
    return 0;
}

static int add_path(cJSON *paths, const char *path) {
    cJSON *text = cJSON_CreateString(path);
    if (text == NULL || !cJSON_AddItemToArray(paths, text)) {
        cJSON_Delete(text);
        return 0;
    }
    return 1;
}

void runtime_free_entry_leftovers(runtime_entry_leftovers *found) {
    cJSON_Delete(found->changed);
    cJSON_Delete(found->paths);
    spisor_memory_release(found->sequences);
    memset(found, 0, sizeof *found);
}

/**
 * The folder above which no link is asked about: the state place for a root in it, else the folder that holds the
 * root, freed; NULL when memory runs out.
 */
static char *trusted_folder(const char *state, const char *root) {
    int out_of_memory = 0;
    int is_in_state = is_within(state, root, &out_of_memory);
    size_t length = strlen(root);
    while (length > 0 && !spisor_is_host_separator(root[length - 1])) {
        length--;
    }
    return out_of_memory ? NULL : is_in_state ? spisor_copy_text(state) : spisor_copy_bytes(root, length);
}

/** runtime_entry_step_of, but what lies behind a link beneath trusted is the user's own; 0 when memory runs out. */
static int step_of(const char *trusted, const cJSON *changes, const cJSON *records, const cJSON *record,
                   runtime_entry_step *step) {
    int out_of_memory = 0;
    if (!runtime_entry_step_of(records, record, changes, step)) {
        return 0;
    }
    if (*step == RUNTIME_ENTRY_TAKEN_BACK &&
        is_through_a_link(trusted, runtime_entry_place(record), &out_of_memory)) {
        *step = RUNTIME_ENTRY_LEFT;
    }
    return !out_of_memory;
}

/** Sorts one record of the host's into found: 0 when memory runs out. */
static int sort_leftover(const char *trusted, const char *root, const cJSON *changes, const cJSON *records,
                         const cJSON *record, int among_changed, runtime_entry_leftovers *found) {
    int out_of_memory = 0;
    const char *path = runtime_entry_place(record);
    runtime_entry_step step = RUNTIME_ENTRY_STANDS;
    if (!is_within(root, path, &out_of_memory)) {
        return !out_of_memory;
    }
    if (!step_of(trusted, changes, records, record, &step)) {
        return 0;
    }
    if (among_changed) {
        return step != RUNTIME_ENTRY_LEFT || add_path(found->changed, path);
    }
    if (step != RUNTIME_ENTRY_TAKEN_BACK || holds_one_of(path, found->changed, &out_of_memory)) {
        return !out_of_memory;
    }
    found->sequences[found->count++] = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "sequence"));
    return !out_of_memory && add_path(found->paths, path);
}

/** Fills found from the host's stored records, the changed files first, so a folder holding one is left with it. */
static int sort_records(const char *trusted, const char *root, const cJSON *changes, const cJSON *records,
                        runtime_entry_leftovers *found) {
    found->sequences = spisor_memory_allocate(((size_t)cJSON_GetArraySize(records) + 1) * sizeof *found->sequences);
    found->paths = cJSON_CreateArray();
    found->changed = cJSON_CreateArray();
    int complete = found->sequences != NULL && found->paths != NULL && found->changed != NULL;
    for (int among_changed = 1; among_changed >= 0; among_changed--) {
        const cJSON *record;
        cJSON_ArrayForEach(record, records) {
            complete = complete && sort_leftover(trusted, root, changes, records, record, among_changed, found);
        }
    }
    return complete;
}

static int find_beneath(const char *state, const char *host, const char *root, const cJSON *changes,
                        runtime_entry_leftovers *found) {
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(state, host, &registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        return loaded != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    }
    char *trusted = trusted_folder(state, root);
    int complete = trusted != NULL &&
                   sort_records(trusted, root, changes, cJSON_GetObjectItemCaseSensitive(registration, "changes"),
                                found);
    spisor_memory_release(trusted);
    cJSON_Delete(registration);
    return complete;
}

int runtime_find_entry_leftovers(const char *state, const char *host, const char *root, const cJSON *changes,
                                 runtime_entry_leftovers *found) {
    memset(found, 0, sizeof *found);
    char *normal_state = runtime_change_normal_path(state);
    char *normal_root = runtime_change_normal_path(root);
    int complete = normal_state != NULL && normal_root != NULL &&
                   find_beneath(normal_state, host, normal_root, changes, found);
    spisor_memory_release(normal_root);
    spisor_memory_release(normal_state);
    return complete;
}

int runtime_take_back_entry_leftovers(const char *state, const char *host, const char *root, const cJSON *changes,
                                      runtime_entry_leftovers *found) {
    int out_of_memory = 0;
    int is_stuck = found->count > 0 && !runtime_changes_reverse_listed_held(state, host, found->sequences,
                                                                            found->count, &out_of_memory);
    if (is_stuck && !out_of_memory) {
        runtime_free_entry_leftovers(found);
        return runtime_find_entry_leftovers(state, host, root, changes, found);
    }
    cJSON_Delete(found->paths);
    found->paths = NULL;
    found->count = 0;
    return !out_of_memory;
}
