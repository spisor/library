#include "entry_places.h"

#include <string.h>

#include "allocation.h"
#include "change_kinds.h"
#include "directory_tree.h"
#include "host_path.h"
#include "json_members.h"
#include "spisor/file.h"

/** What a version has at a place, or wants there: nothing, a file it writes whole, something in a file, a folder. */
typedef enum place_use { NOTHING, WHOLE, SET_IN, FOLDER, PLACE_USES } place_use;

typedef enum place_state { AS_LEFT, CHANGED, GONE, PLACE_STATES } place_state;

#define STANDS RUNTIME_ENTRY_STANDS
#define FORGOTTEN RUNTIME_ENTRY_FORGOTTEN
#define REPLACED RUNTIME_ENTRY_REPLACED
#define TAKEN_BACK RUNTIME_ENTRY_TAKEN_BACK
#define LEFT RUNTIME_ENTRY_LEFT

/** By what was there, what is wanted there, and what lies on the disk. */
static const runtime_entry_step STEPS[PLACE_USES][PLACE_USES][PLACE_STATES] = {
    [WHOLE] = {[NOTHING] = {TAKEN_BACK, LEFT, TAKEN_BACK},
               [WHOLE] = {STANDS, STANDS, FORGOTTEN},
               [SET_IN] = {REPLACED, FORGOTTEN, FORGOTTEN},
               [FOLDER] = {REPLACED, FORGOTTEN, FORGOTTEN}},
    [SET_IN] = {[NOTHING] = {TAKEN_BACK, TAKEN_BACK, TAKEN_BACK},
                [WHOLE] = {REPLACED, STANDS, FORGOTTEN},
                [SET_IN] = {STANDS, STANDS, FORGOTTEN},
                [FOLDER] = {REPLACED, STANDS, FORGOTTEN}},
    [FOLDER] = {[NOTHING] = {TAKEN_BACK, LEFT, TAKEN_BACK},
                [WHOLE] = {STANDS, STANDS, FORGOTTEN},
                [SET_IN] = {STANDS, STANDS, FORGOTTEN},
                [FOLDER] = {STANDS, STANDS, FORGOTTEN}},
};

const char *runtime_entry_place(const cJSON *change) {
    const char *path = runtime_json_text(change, "path");
    return path != NULL ? path : runtime_json_text(change, "file");
}

static place_use use_of(const cJSON *change) {
    const char *kind = runtime_json_text(change, "kind");
    return kind == NULL                       ? NOTHING
           : strcmp(kind, "file") == 0        ? WHOLE
           : strcmp(kind, "directory") == 0   ? FOLDER
           : runtime_json_text(change, "file") != NULL ? SET_IN
                                                       : NOTHING;
}

static int is_same_place(const cJSON *left, const cJSON *right) {
    const char *here = runtime_entry_place(left);
    const char *there = runtime_entry_place(right);
    return here != NULL && there != NULL && runtime_change_paths_equal(here, there);
}

static int is_in_force(const cJSON *record) {
    return !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "reversed"));
}

/** Whether both set the same member of a file, to whatever value, or put the same line into it. */
static int sets_the_same(const cJSON *record, const cJSON *change) {
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(record, "key");
    return runtime_change_repeats(record, change) ||
           (key != NULL && cJSON_Compare(key, cJSON_GetObjectItemCaseSensitive(change, "key"), 1));
}

/** The change that wants something where record is, NULL for none; a member is wanted only by a change that sets it. */
static const cJSON *wanting_change(const cJSON *changes, const cJSON *record) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        int is_member_of_it = use_of(record) == SET_IN && use_of(change) == SET_IN;
        if (is_same_place(record, change) && (!is_member_of_it || sets_the_same(record, change))) {
            return change;
        }
    }
    return NULL;
}

/** Whether a record in force says the host left the file at path with digest; a line's record says nothing of that. */
static int is_as_recorded(const cJSON *records, const char *path, const char *digest) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *place = runtime_entry_place(record);
        const char *own = runtime_json_text(record, "digest");
        const char *written = own != NULL ? own : runtime_json_text(record, "after");
        if (place != NULL && use_of(record) != FOLDER && is_in_force(record) &&
            (written == NULL || strcmp(written, digest) == 0) && runtime_change_paths_equal(place, path)) {
            return 1;
        }
    }
    return 0;
}

/** Whether the file at path holds bytes no record of the host's left, or cannot be read. */
static int holds_other_bytes(const cJSON *records, const char *path, int *out_of_memory) {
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

/** What a record in force has at path, a file or folder the host made before something it only set in a file. */
static place_use recorded_use(const cJSON *records, const char *path) {
    place_use found = NOTHING;
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *place = runtime_entry_place(record);
        if (place != NULL && is_in_force(record) && runtime_change_paths_equal(place, path) &&
            (found == NOTHING || found == SET_IN)) {
            found = use_of(record);
        }
    }
    return found;
}

/**
 * Whether the folder at path holds what no record names, or a file of settings with more in it than the host put there.
 *
 * @implNote A file the host wrote whole is looked at for itself, so one the user changed is named and not its folder.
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
        place_use use = held == NULL ? NOTHING : recorded_use(records, held);
        *out_of_memory = held == NULL;
        is_found = held != NULL &&
                   (use == NOTHING || (use == SET_IN && holds_other_bytes(records, held, out_of_memory)));
        spisor_memory_release(held);
    }
    runtime_free_directory_listing(&listing);
    return is_found;
}

/** Whether a record in force says the host made the file at path to put something into it. */
static int is_made_to_set(const cJSON *records, const char *path) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        if (use_of(record) == SET_IN && is_in_force(record) &&
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "created")) &&
            runtime_change_paths_equal(runtime_entry_place(record), path)) {
            return 1;
        }
    }
    return 0;
}

static int is_changed(const cJSON *records, const cJSON *record, int *out_of_memory) {
    const char *path = runtime_entry_place(record);
    if (use_of(record) == FOLDER) {
        return holds_unrecorded(records, path, out_of_memory);
    }
    int is_linked = spisor_is_link(path, out_of_memory);
    return !*out_of_memory && (is_linked || (use_of(record) == SET_IN && !is_made_to_set(records, path)) ||
                               holds_other_bytes(records, path, out_of_memory));
}

/** @implNote A file that is gone and that the new entry only sets something in, without making it, is not missed. */
static int state_of(const cJSON *records, const cJSON *record, const cJSON *wanting, place_state *state) {
    int out_of_memory = 0;
    runtime_entry_kind found = runtime_probe_entry(runtime_entry_place(record));
    int makes_it = use_of(wanting) != SET_IN || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(wanting, "create"));
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return 0;
    }
    if (found == RUNTIME_ENTRY_MISSING) {
        *state = makes_it ? GONE : CHANGED;
        return 1;
    }
    *state = is_changed(records, record, &out_of_memory) ? CHANGED : AS_LEFT;
    return !out_of_memory;
}

int runtime_entry_step_of(const cJSON *records, const cJSON *record, const cJSON *changes, runtime_entry_step *step) {
    const cJSON *wanting = wanting_change(changes, record);
    place_use had = use_of(record);
    place_state state = AS_LEFT;
    *step = STANDS;
    if (had == NOTHING || !is_in_force(record)) {
        return 1;
    }
    if (!state_of(records, record, wanting, &state)) {
        return 0;
    }
    *step = STEPS[had][use_of(wanting)][state];
    return 1;
}

static const char *conflict_of(const cJSON *earlier, const cJSON *change) {
    if (!is_same_place(earlier, change)) {
        return NULL;
    }
    if (use_of(earlier) != use_of(change)) {
        return "the entry wants two things at one path: a file it writes whole, something set in a file, or a folder";
    }
    if (use_of(change) == WHOLE) {
        return "the entry writes one file twice";
    }
    return use_of(change) == SET_IN && sets_the_same(earlier, change) &&
                   cJSON_HasObjectItem(change, "key") && !runtime_change_repeats(earlier, change)
               ? "the entry sets one member of a file to two values"
               : NULL;
}

const char *runtime_entry_conflict(const cJSON *changes) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        for (const cJSON *earlier = changes->child; earlier != change; earlier = earlier->next) {
            const char *conflict = conflict_of(earlier, change);
            if (conflict != NULL) {
                return conflict;
            }
        }
    }
    return NULL;
}
