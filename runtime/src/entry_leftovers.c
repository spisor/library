#include "entry_leftovers.h"

#include <string.h>

#include "allocation.h"
#include "catalog_text.h"
#include "change_kinds.h"
#include "changes.h"
#include "directory_tree.h"
#include "json_members.h"
#include "path_separator.h"
#include "host_path.h"
#include "registry.h"
#include "spisor/file.h"
#include "text_copy.h"

#define STUCK_MESSAGE "what a version before put into the entry could not be taken back: "
#define STUCK_FIX "close the programs that use it, then " RUNTIME_REINSTALL_FIX
#define CHANGED_MESSAGE "a version before put this into the entry and you changed it since, so it was left: "
#define CHANGED_FIX "move it to another folder or delete it, then " RUNTIME_REINSTALL_FIX

/** What only a version before declared: the changes to take back, and the paths the user changed since. */
typedef struct leftovers {
    double *sequences;
    size_t count;
    cJSON *paths;
    cJSON *changed;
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

static int is_recorded(const cJSON *records, const char *path) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *recorded = runtime_json_text(record, "path");
        if (recorded != NULL && runtime_change_paths_equal(recorded, path) &&
            !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed"))) {
            return 1;
        }
    }
    return 0;
}

/** Whether the folder at path holds what no record names; 0 with *out_of_memory set when memory runs out. */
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
        is_found = held != NULL && !is_recorded(records, held);
        spisor_memory_release(held);
    }
    runtime_free_directory_listing(&listing);
    return is_found;
}

/** Whether the file at path holds other bytes than those of digest, or cannot be read; one that is gone does not. */
static int holds_other_bytes(const char *path, const char *written, int *out_of_memory) {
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
    return !*out_of_memory && (written == NULL || strcmp(written, digest) != 0);
}

/** Whether what record names is no longer as the host left it, or a link now stands in its path beneath state. */
static int is_changed(const char *state, const cJSON *records, const cJSON *record, int *out_of_memory) {
    const char *kind = runtime_json_text(record, "kind");
    const char *path = runtime_json_text(record, "path");
    if (is_through_a_link(state, path, out_of_memory) || *out_of_memory) {
        return !*out_of_memory;
    }
    return kind != NULL && strcmp(kind, "file") == 0
               ? holds_other_bytes(path, runtime_json_text(record, "digest"), out_of_memory)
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

static void free_leftovers(leftovers *found) {
    cJSON_Delete(found->changed);
    cJSON_Delete(found->paths);
    spisor_memory_release(found->sequences);
}

/** Sorts one record of the loader's into found: 0 when memory runs out. */
static int sort_leftover(const char *state, const char *root, const cJSON *changes, const cJSON *records,
                         const cJSON *record, int among_changed, leftovers *found) {
    int out_of_memory = 0;
    const char *path = runtime_json_text(record, "path");
    if (!is_leftover(root, changes, record, &out_of_memory)) {
        return !out_of_memory;
    }
    if (among_changed) {
        return is_changed(state, records, record, &out_of_memory) ? add_path(found->changed, path) : !out_of_memory;
    }
    if (holds_one_of(path, found->changed, &out_of_memory) || out_of_memory) {
        return !out_of_memory;
    }
    found->sequences[found->count++] = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(record, "sequence"));
    return add_path(found->paths, path);
}

/**
 * Fills found from the loader's stored record, the changed files first, so that a folder holding one is left with it;
 * 0 when memory runs out. The caller frees it either way.
 */
static int find_leftovers(const char *state, const char *loader, const char *root, const cJSON *changes,
                          leftovers *found) {
    memset(found, 0, sizeof *found);
    cJSON *registration = NULL;
    runtime_registry_answer loaded = runtime_registry_load(state, loader, &registration);
    if (loaded != RUNTIME_REGISTRY_OK) {
        return loaded != RUNTIME_REGISTRY_OUT_OF_MEMORY;
    }
    const cJSON *records = cJSON_GetObjectItemCaseSensitive(registration, "changes");
    found->sequences = spisor_memory_allocate(((size_t)cJSON_GetArraySize(records) + 1) * sizeof *found->sequences);
    found->paths = cJSON_CreateArray();
    found->changed = cJSON_CreateArray();
    int complete = found->sequences != NULL && found->paths != NULL && found->changed != NULL;
    for (int among_changed = 1; among_changed >= 0; among_changed--) {
        const cJSON *record;
        cJSON_ArrayForEach(record, records) {
            complete = complete && sort_leftover(state, root, changes, records, record, among_changed, found);
        }
    }
    cJSON_Delete(registration);
    return complete;
}

/** @implNote What the answer said already, of files from before spisor, is said again by the next entry written. */
static int say_what_stayed(const cJSON *paths, const char *message, const char *fix, cJSON *answer) {
    runtime_catalog_text text;
    const cJSON *path;
    runtime_catalog_text_start(&text);
    runtime_catalog_text_add(&text, message);
    cJSON_ArrayForEach(path, paths) {
        runtime_catalog_text_add(&text, path == paths->child ? "" : ", ");
        runtime_catalog_text_add(&text, path->valuestring);
    }
    char *said = runtime_catalog_text_finish(&text);
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "message");
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "fix");
    int complete = said != NULL && runtime_json_add_text(answer, "message", said) &&
                   runtime_json_add_text(answer, "fix", fix);
    spisor_memory_release(said);
    return complete;
}

int runtime_take_back_entry_leftovers(const char *state, const char *loader, const char *root, const cJSON *changes,
                                      cJSON *answer) {
    leftovers found;
    int out_of_memory = 0;
    int complete = find_leftovers(state, loader, root, changes, &found);
    int is_stuck = complete && found.count > 0 &&
                   !runtime_changes_reverse_listed_held(state, loader, found.sequences, found.count, &out_of_memory);
    if (is_stuck && !out_of_memory) {
        free_leftovers(&found);
        complete = find_leftovers(state, loader, root, changes, &found) &&
                   say_what_stayed(found.paths, STUCK_MESSAGE, STUCK_FIX, answer);
    } else if (complete && !out_of_memory && cJSON_GetArraySize(found.changed) > 0) {
        complete = say_what_stayed(found.changed, CHANGED_MESSAGE, CHANGED_FIX, answer);
    }
    free_leftovers(&found);
    return complete && !out_of_memory;
}
