#include "entry_leftovers.h"

#include <string.h>

#include "allocation.h"
#include "change_kinds.h"
#include "changes.h"
#include "directory_tree.h"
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

static int is_declared(const cJSON *changes, const cJSON *record) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (runtime_change_repeats(record, change)) {
            return 1;
        }
    }
    return 0;
}

/** The file or folder record is about: what the host made, or the file it put a member or a line into. */
static const char *place_of(const cJSON *record) {
    const char *path = runtime_json_text(record, "path");
    return path != NULL ? path : runtime_json_text(record, "file");
}

/** Whether a change sets the member record set, to whatever value: taking record back would undo what now stands. */
static int is_set_anew(const cJSON *changes, const cJSON *record) {
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(record, "key");
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        const char *file = runtime_json_text(change, "file");
        if (key != NULL && file != NULL && runtime_change_paths_equal(file, runtime_json_text(record, "file")) &&
            cJSON_Compare(cJSON_GetObjectItemCaseSensitive(change, "key"), key, 1)) {
            return 1;
        }
    }
    return 0;
}

static int is_leftover(const char *root, const cJSON *changes, const cJSON *record, int *out_of_memory) {
    return !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed")) &&
           is_within(root, place_of(record), out_of_memory) && !is_declared(changes, record) &&
           !is_set_anew(changes, record);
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

/** Whether an unreversed record is about path, with only_whole one that made the file or folder there. */
static int is_recorded(const cJSON *records, const char *path, int only_whole) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *recorded = only_whole ? runtime_json_text(record, "path") : place_of(record);
        if (recorded != NULL && runtime_change_paths_equal(recorded, path) &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed"))) {
            return 1;
        }
    }
    return 0;
}

/** Whether an unreversed record says the host left the file at path so, one of a profile line saying nothing of it. */
static int is_as_recorded(const cJSON *records, const char *path, const char *digest) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *place = place_of(record);
        const char *own = runtime_json_text(record, "digest");
        const char *written = own != NULL ? own : runtime_json_text(record, "after");
        if (place != NULL && (written == NULL || strcmp(written, digest) == 0) &&
            runtime_change_paths_equal(place, path) &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed"))) {
            return 1;
        }
    }
    return 0;
}

/** Whether the file at path holds bytes no record of the host's left, or cannot be read; one that is gone does not. */
static int holds_other_bytes(const cJSON *records, const char *path, int *out_of_memory) {
    runtime_entry_kind found = runtime_probe_entry(path);
    *out_of_memory = found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
    if (*out_of_memory || found == RUNTIME_ENTRY_MISSING) {
        return 0;
    }
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    char digest[RUNTIME_CHANGE_DIGEST_SIZE] = "";
    if (bytes != NULL) {
        runtime_change_digest(bytes, length, digest);
    }
    spisor_memory_release(bytes);
    return !*out_of_memory && !is_as_recorded(records, path, digest);
}

/**
 * Whether the folder at path holds what no record names, or more in a file of settings than the host put there; 0 with
 * *out_of_memory set when memory runs out.
 */
static int holds_unrecorded(const cJSON *records, const char *path, int *out_of_memory) {
    runtime_directory_listing listing;
    spisor_status listed = runtime_list_directory(path, &listing);
    *out_of_memory = listed == SPISOR_OUT_OF_MEMORY;
    if (listed != SPISOR_OK) {
        return 0;
    }
    int is_found = 0;
    for (size_t index = 0; index < listing.count && !is_found && !*out_of_memory; index++) {
        const char *segments[2] = {path, listing.entries[index].name};
        char *held = runtime_joined_segments(segments, 2);
        *out_of_memory = held == NULL;
        is_found = held != NULL && (!is_recorded(records, held, 0) ||
                                    (!is_recorded(records, held, 1) &&
                                     holds_other_bytes(records, held, out_of_memory)));
        spisor_memory_release(held);
    }
    runtime_free_directory_listing(&listing);
    return is_found;
}

/** Whether what record names is no longer as the host left it, or a link now stands in its path beneath trusted. */
static int is_changed(const char *trusted, const cJSON *records, const cJSON *record, int *out_of_memory) {
    const char *kind = runtime_json_text(record, "kind");
    const char *path = place_of(record);
    if (is_through_a_link(trusted, path, out_of_memory) || *out_of_memory) {
        return !*out_of_memory;
    }
    if (kind == NULL || runtime_json_text(record, "path") == NULL) {
        return 0;
    }
    return strcmp(kind, "file") == 0 ? holds_other_bytes(records, path, out_of_memory)
                                     : holds_unrecorded(records, path, out_of_memory);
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

/** Sorts one record of the host's into found: 0 when memory runs out. */
static int sort_leftover(const char *trusted, const char *root, const cJSON *changes, const cJSON *records,
                         const cJSON *record, int among_changed, runtime_entry_leftovers *found) {
    int out_of_memory = 0;
    const char *path = place_of(record);
    if (!is_leftover(root, changes, record, &out_of_memory)) {
        return !out_of_memory;
    }
    if (among_changed) {
        return is_changed(trusted, records, record, &out_of_memory) ? add_path(found->changed, path) : !out_of_memory;
    }
    if (holds_one_of(path, found->changed, &out_of_memory) || out_of_memory) {
        return !out_of_memory;
    }
    found->sequences[found->count++] = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "sequence"));
    return add_path(found->paths, path);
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
