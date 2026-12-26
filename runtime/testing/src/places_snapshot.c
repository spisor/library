#include <string.h>

#include "answer_storage.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "host_path.h"
#include "operations.h"
#include "sha256_file.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"

#define ARGUMENT_SHAPE SPISOR_SHAPE_THROUGH(runtime_testing_real_places_argument, environment_count)
#define LOCK_SUFFIX ".lock"

/** The entries found so far, their texts already held in the answer's storage. */
typedef struct found_entries {
    runtime_testing_snapshot_entry *entries;
    size_t count;
    size_t capacity;
    void **storage;
} found_entries;

static int has_lock_suffix(const char *name) {
    size_t length = strlen(name);
    return length >= sizeof LOCK_SUFFIX - 1 && strcmp(name + length - (sizeof LOCK_SUFFIX - 1), LOCK_SUFFIX) == 0;
}

/**
 * Whether an entry is one a live host writes on every run, whatever a test does: its logs, its process records and its
 * locks.
 *
 * @implNote Left out so a host the user runs beside a suite cannot fail it. A test's leak still shows, since it lands
 * where the snapshot looks: an install, a setting, a store or the secrets file.
 */
static int is_written_by_every_live_run(const char *name) {
    return strcmp(name, "logs") == 0 || strcmp(name, "processes") == 0 || has_lock_suffix(name);
}

static int grow(found_entries *found) {
    size_t capacity = found->capacity == 0 ? 64 : found->capacity * 2;
    runtime_testing_snapshot_entry *grown = spisor_memory_reallocate(found->entries, capacity * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    found->entries = grown;
    found->capacity = capacity;
    return 1;
}

static spisor_status add_entry(found_entries *found, const char *path, const char *sha256, uint64_t size) {
    runtime_testing_snapshot_entry *entry;
    if (found->count == found->capacity && !grow(found)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    entry = &found->entries[found->count];
    entry->sha256 = NULL;
    entry->size = size;
    if (!runtime_storage_copy(found->storage, path, &entry->path) ||
        !runtime_storage_copy(found->storage, sha256, &entry->sha256)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    found->count++;
    return SPISOR_OK;
}

/** A file that cannot be read, as one a writer is replacing can be, is left out rather than failing the snapshot. */
static spisor_status add_file(found_entries *found, const char *path) {
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
    uint64_t size = 0;
    spisor_status status = runtime_sha256_file_sized(path, sha256, &size);
    if (status == SPISOR_REFUSED) {
        return SPISOR_OK;
    }
    return status == SPISOR_OK ? add_entry(found, path, sha256, size) : status;
}

static spisor_status add_folder_tree(found_entries *found, const char *folder);

static spisor_status add_listed(found_entries *found, const char *folder, const spisor_directory_entry *listed) {
    spisor_status status;
    char *path;
    if (is_written_by_every_live_run(listed->name) || (!listed->is_directory && !listed->is_file)) {
        return SPISOR_OK;
    }
    path = runtime_joined(folder, listed->name);
    if (path == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (listed->is_directory) {
        status = add_entry(found, path, NULL, 0);
        status = status == SPISOR_OK ? add_folder_tree(found, path) : status;
    } else {
        status = add_file(found, path);
    }
    spisor_memory_release(path);
    return status;
}

/** Everything below `folder`; a folder that cannot be listed holds nothing the snapshot can see. */
static spisor_status add_folder_tree(found_entries *found, const char *folder) {
    spisor_directory_listing listing = {NULL, 0};
    spisor_status status = spisor_list_directory(folder, &listing);
    if (status == SPISOR_REFUSED) {
        return SPISOR_OK;
    }
    for (size_t index = 0; status == SPISOR_OK && index < listing.count; index++) {
        status = add_listed(found, folder, &listing.entries[index]);
    }
    spisor_free_directory_listing(&listing);
    return status;
}

static spisor_status add_place(found_entries *found, const char *place) {
    switch (runtime_probe_entry(place)) {
    case RUNTIME_ENTRY_DIRECTORY:
        return add_folder_tree(found, place);
    case RUNTIME_ENTRY_OTHER:
        return runtime_is_real_file(place) ? add_file(found, place) : SPISOR_OK;
    case RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY:
        return SPISOR_OUT_OF_MEMORY;
    default:
        return SPISOR_OK;
    }
}

static spisor_status answer_entries(found_entries *found, runtime_testing_places_snapshot_answer *answer) {
    runtime_testing_snapshot_entry *entries = NULL;
    if (!runtime_storage_take_array(&answer->storage, found->count, sizeof *entries, (void **)&entries)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (found->count > 0) {
        memcpy(entries, found->entries, found->count * sizeof *entries);
    }
    answer->entries = entries;
    answer->entry_count = found->count;
    return SPISOR_OK;
}

static spisor_status snapshot_places(const runtime_testing_real_places_answer *places,
                                     runtime_testing_places_snapshot_answer *answer) {
    found_entries found = {NULL, 0, 0, &answer->storage};
    spisor_status status = SPISOR_OK;
    for (size_t index = 0; status == SPISOR_OK && index < places->path_count; index++) {
        status = add_place(&found, places->paths[index]);
    }
    status = status == SPISOR_OK ? answer_entries(&found, answer) : status;
    spisor_memory_release(found.entries);
    if (status != SPISOR_OK) {
        runtime_release_stored_answer(answer, RUNTIME_TESTING_PLACES_SNAPSHOT_ANSWER_SHAPE);
    }
    return status;
}

spisor_status runtime_testing_places_snapshot(void *context, const runtime_testing_real_places_argument *argument,
                                              runtime_testing_places_snapshot_answer *answer,
                                              spisor_refusal *refusal) {
    runtime_testing_real_places_answer places = SPISOR_INIT(runtime_testing_real_places_answer);
    spisor_status status;
    if (argument == NULL || !spisor_has_shape(argument->size, ARGUMENT_SHAPE) ||
        !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, RUNTIME_TESTING_PLACES_SNAPSHOT_ANSWER_SHAPE, answer->entry_count)) {
        return spisor_refuse_shape(refusal, "runtime.testing's places_snapshot");
    }
    status = runtime_testing_real_places(context, argument, &places, refusal);
    if (status == SPISOR_OK) {
        status = snapshot_places(&places, answer);
        runtime_release_stored_answer(&places, RUNTIME_TESTING_REAL_PLACES_ANSWER_SHAPE);
    }
    return status;
}
