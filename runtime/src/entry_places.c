#include "entry_places.h"

#include <string.h>

#include "abandoned_writes.h"
#include "allocation.h"
#include "change_kinds.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "host_path.h"
#include "json_members.h"
#include "spisor/file.h"
#include "spisor/json_file.h"
#include "text_builder.h"

/** What a version has at a place, for good: nothing, a file it writes whole, members or lines in a file, a folder. */
typedef enum place_use { NOTHING, WHOLE, MEMBER, LINE, FOLDER, PLACE_USES } place_use;

/** What the next version wants where one had something. */
typedef enum place_wish { NOT_WANTED, AS_BEFORE, ANEW, OF_ANOTHER_KIND, PLACE_WISHES } place_wish;

typedef enum place_state { AS_LEFT, CHANGED, GONE, PLACE_STATES } place_state;

#define STANDS RUNTIME_ENTRY_STANDS
#define FORGOTTEN RUNTIME_ENTRY_FORGOTTEN
#define SET_ASIDE RUNTIME_ENTRY_SET_ASIDE
#define TAKEN_BACK RUNTIME_ENTRY_TAKEN_BACK
#define LEFT RUNTIME_ENTRY_LEFT
#define REFUSED RUNTIME_ENTRY_REFUSED

/** By what was there, what is wanted there, and what lies on the disk. */
static const runtime_entry_step STEPS[PLACE_USES][PLACE_WISHES][PLACE_STATES] = {
    [WHOLE] = {[NOT_WANTED] = {TAKEN_BACK, LEFT, FORGOTTEN},
               [AS_BEFORE] = {STANDS, STANDS, FORGOTTEN},
               [ANEW] = {STANDS, SET_ASIDE, FORGOTTEN},
               [OF_ANOTHER_KIND] = {REFUSED, REFUSED, REFUSED}},
    [MEMBER] = {[NOT_WANTED] = {TAKEN_BACK, TAKEN_BACK, FORGOTTEN},
                [AS_BEFORE] = {STANDS, STANDS, FORGOTTEN},
                [ANEW] = {STANDS, STANDS, FORGOTTEN},
                [OF_ANOTHER_KIND] = {REFUSED, REFUSED, REFUSED}},
    [LINE] = {[NOT_WANTED] = {TAKEN_BACK, TAKEN_BACK, FORGOTTEN},
              [AS_BEFORE] = {STANDS, STANDS, FORGOTTEN},
              [ANEW] = {STANDS, STANDS, FORGOTTEN},
              [OF_ANOTHER_KIND] = {REFUSED, REFUSED, REFUSED}},
    [FOLDER] = {[NOT_WANTED] = {TAKEN_BACK, LEFT, FORGOTTEN},
                [AS_BEFORE] = {STANDS, STANDS, FORGOTTEN},
                [ANEW] = {STANDS, STANDS, FORGOTTEN},
                [OF_ANOTHER_KIND] = {REFUSED, REFUSED, REFUSED}},
};

int runtime_is_within(const char *root, const char *path, int *out_of_memory) {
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

const char *runtime_entry_place(const cJSON *change) {
    const char *path = runtime_json_text(change, "path");
    return path != NULL ? path : runtime_json_text(change, "file");
}

static place_use use_of(const cJSON *change) {
    const char *kind = runtime_json_text(change, "kind");
    if (kind == NULL) {
        return NOTHING;
    }
    if (strcmp(kind, "file") == 0) {
        return WHOLE;
    }
    if (strcmp(kind, "directory") == 0) {
        return FOLDER;
    }
    if (strcmp(kind, "json-key") == 0) {
        return MEMBER;
    }
    return strcmp(kind, "profile-line") == 0 ? LINE : NOTHING;
}

static int is_set_in(const cJSON *change) {
    return use_of(change) == MEMBER || use_of(change) == LINE;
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

/** Whether the member one sets lies in the member the other sets, in the same file. */
static int is_member_in_member(const cJSON *left, const cJSON *right) {
    const cJSON *here = cJSON_GetObjectItemCaseSensitive(left, "key");
    const cJSON *there = cJSON_GetObjectItemCaseSensitive(right, "key");
    if (!cJSON_IsArray(here) || !cJSON_IsArray(there) || cJSON_GetArraySize(here) == cJSON_GetArraySize(there)) {
        return 0;
    }
    const cJSON *own = here->child;
    const cJSON *other = there->child;
    while (own != NULL && other != NULL && cJSON_Compare(own, other, 1)) {
        own = own->next;
        other = other->next;
    }
    return own == NULL || other == NULL;
}

/** The bytes of the file at path as text, freed; NULL when it cannot be read, *out_of_memory set when for memory. */
static char *text_at(const char *path, int *out_of_memory) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    char *text = (char *)spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return text;
}

/** The first record in force from record on that puts something into the file at path; NULL for none. */
static const cJSON *next_set_in(const cJSON *record, const char *path) {
    while (record != NULL && !(is_set_in(record) && is_in_force(record) &&
                               runtime_change_paths_equal(runtime_entry_place(record), path))) {
        record = record->next;
    }
    return record;
}

/** Takes the member at key out of object when it is value, with each object around it that is empty then. */
static void take_out(cJSON *object, const cJSON *key, const cJSON *value) {
    cJSON *member = cJSON_GetObjectItemCaseSensitive(object, key->valuestring);
    if (member != NULL && key->next != NULL) {
        take_out(member, key->next, value);
    }
    int is_done = member != NULL && (key->next == NULL ? cJSON_Compare(member, value, 1)
                                                       : cJSON_IsObject(member) && member->child == NULL);
    if (is_done) {
        cJSON_Delete(cJSON_DetachItemViaPointer(object, member));
    }
}

/** Whether taking record back puts a value there that the host did not set itself just before. */
static int gives_back_a_value(const cJSON *records, const cJSON *record) {
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(record, "previous");
    const cJSON *before = NULL;
    for (const cJSON *earlier = next_set_in(records->child, runtime_entry_place(record)); earlier != record;
         earlier = next_set_in(earlier->next, runtime_entry_place(record))) {
        before = sets_the_same(earlier, record) ? earlier : before;
    }
    return previous != NULL &&
           (before == NULL || !cJSON_Compare(previous, cJSON_GetObjectItemCaseSensitive(before, "value"), 1));
}

/** Whether json holds more than the members the records set in the file at path, or will once they are taken back. */
static int holds_other_members(const cJSON *records, const char *path, cJSON *json) {
    for (const cJSON *record = next_set_in(records->child, path); record != NULL;
         record = next_set_in(record->next, path)) {
        const cJSON *key = cJSON_GetObjectItemCaseSensitive(record, "key");
        if (gives_back_a_value(records, record)) {
            return 1;
        }
        if (key != NULL && key->child != NULL) {
            take_out(json, key->child, cJSON_GetObjectItemCaseSensitive(record, "value"));
        }
    }
    return !cJSON_IsObject(json) || json->child != NULL;
}

static int is_recorded_line(const cJSON *records, const char *path, const char *line, size_t length) {
    for (const cJSON *record = next_set_in(records->child, path); record != NULL;
         record = next_set_in(record->next, path)) {
        const char *own = runtime_json_text(record, "line");
        if (own != NULL && strlen(own) == length && strncmp(own, line, length) == 0) {
            return 1;
        }
    }
    return length == 0;
}

/** Whether text holds a line that no record put into the file at path. */
static int holds_other_lines(const cJSON *records, const char *path, const char *text) {
    while (*text != 0) {
        size_t length = strcspn(text, "\r\n");
        if (!is_recorded_line(records, path, text, length)) {
            return 1;
        }
        text += length;
        text += strspn(text, "\r\n");
    }
    return 0;
}

/** Whether a record in force says the host made the file at path, which it set something in. */
static int is_made_file(const cJSON *records, const char *path) {
    for (const cJSON *record = next_set_in(records->child, path); record != NULL;
         record = next_set_in(record->next, path)) {
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "created"))) {
            return 1;
        }
    }
    return 0;
}

/** Whether the file the host made to set record in holds nothing any more: no text, or an object with no member. */
static int is_emptied(const cJSON *records, const cJSON *record, int *out_of_memory) {
    static const char *const BLANK = " \t\r\n";
    const char *path = runtime_entry_place(record);
    if (!is_set_in(record) || !is_made_file(records, path)) {
        return 0;
    }
    char *text = text_at(path, out_of_memory);
    const char *rest = text == NULL ? "nothing read" : text + strspn(text, BLANK);
    if (use_of(record) == MEMBER && *rest == '{') {
        rest += 1 + strspn(rest + 1, BLANK);
        rest += *rest == '}';
        rest += strspn(rest, BLANK);
    }
    int is_empty = *rest == 0;
    spisor_memory_release(text);
    return is_empty;
}

/** Whether the file at path, which records set something in, holds more than they set or was made by somebody else. */
static int holds_more_than_set(const cJSON *records, const char *path, int *out_of_memory) {
    const cJSON *first = next_set_in(records->child, path);
    int has_members = first != NULL && use_of(first) == MEMBER;
    char *text = is_made_file(records, path) ? text_at(path, out_of_memory) : NULL;
    if (text == NULL) {
        return !*out_of_memory;
    }
    spisor_json_file_state state = SPISOR_JSON_FILE_UNREADABLE;
    cJSON *json = has_members ? spisor_parse_json_text((const uint8_t *)text, strlen(text), &state) : NULL;
    *out_of_memory = state == SPISOR_JSON_FILE_OUT_OF_MEMORY;
    int holds_more = has_members ? json == NULL || holds_other_members(records, path, json)
                                 : holds_other_lines(records, path, text);
    cJSON_Delete(json);
    spisor_memory_release(text);
    return holds_more && !*out_of_memory;
}

/** What a record in force has at path. */
static place_use recorded_use(const cJSON *records, const char *path) {
    const cJSON *record;
    cJSON_ArrayForEach(record, records) {
        const char *place = runtime_entry_place(record);
        if (place != NULL && is_in_force(record) && runtime_change_paths_equal(place, path)) {
            return use_of(record);
        }
    }
    return NOTHING;
}

/**
 * Whether the folder at path holds what no record names, or a file of settings with more in it than the host put there.
 *
 * @implNote A file the host wrote whole is looked at for itself, so one the user changed is named and not its folder.
 */
static int holds_unrecorded(const cJSON *records, const char *path, int *out_of_memory) {
    spisor_directory_listing listing;
    spisor_status listed = spisor_list_directory(path, &listing);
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
        int is_only_set_in = use == MEMBER || use == LINE;
        is_found = held != NULL &&
                   (use == NOTHING || (is_only_set_in && holds_more_than_set(records, held, out_of_memory)));
        spisor_memory_release(held);
    }
    spisor_free_directory_listing(&listing);
    return is_found;
}

static place_wish wish_for(const cJSON *record, const cJSON *changes, int *out_of_memory) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (!is_same_place(record, change)) {
            continue;
        }
        if (use_of(record) != use_of(change) || is_member_in_member(record, change)) {
            return OF_ANOTHER_KIND;
        }
        if (!is_set_in(record) || sets_the_same(record, change)) {
            int is_as_before = runtime_change_repeats(record, change) &&
                               !runtime_change_asks_other_bytes(record, change, out_of_memory);
            return is_as_before ? AS_BEFORE : ANEW;
        }
    }
    return NOT_WANTED;
}

/** Whether a change that wants what record made or set would make its file or folder, were that gone. */
static int is_made_again(const cJSON *record, const cJSON *changes) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (is_same_place(record, change) && (!is_set_in(change) || sets_the_same(record, change))) {
            return !is_set_in(change) || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "create"));
        }
    }
    return 1;
}

static int is_changed(const cJSON *records, const cJSON *record, int *out_of_memory) {
    if (use_of(record) == FOLDER) {
        return holds_unrecorded(records, runtime_entry_place(record), out_of_memory);
    }
    int is_linked = spisor_is_link(runtime_entry_place(record), out_of_memory);
    int is_as_written = !is_linked && !*out_of_memory && runtime_change_is_as_written(record, out_of_memory);
    return !*out_of_memory && !is_as_written;
}

/**
 * @implNote A file that is gone and that the new entry only sets something in, without making it, is not missed. What
 * else stands in a file the host sets something in decides nothing about that.
 */
static int state_of(const cJSON *records, const cJSON *record, const cJSON *changes, place_state *state) {
    int out_of_memory = 0;
    runtime_entry_kind found = runtime_probe_entry(runtime_entry_place(record));
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return 0;
    }
    if (found == RUNTIME_ENTRY_MISSING) {
        *state = is_made_again(record, changes) ? GONE : AS_LEFT;
        return 1;
    }
    if (is_set_in(record)) {
        *state = runtime_change_is_taken_out(record, &out_of_memory) ? GONE : AS_LEFT;
    } else {
        *state = is_changed(records, record, &out_of_memory) ? CHANGED : AS_LEFT;
    }
    return !out_of_memory;
}

/** The step the table gives for a member or line the user took out, or a file they deleted, when it is wanted again. */
static runtime_entry_step step_for_gone(const cJSON *records, const cJSON *record, const cJSON *changes,
                                        int *out_of_memory) {
    runtime_entry_kind found =
        use_of(record) == MEMBER ? runtime_probe_entry(runtime_entry_place(record)) : RUNTIME_ENTRY_MISSING;
    if (found == RUNTIME_ENTRY_OTHER) {
        return RUNTIME_ENTRY_SET_AGAIN;
    }
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        *out_of_memory = 1;
        return FORGOTTEN;
    }
    return is_made_again(record, changes) && is_emptied(records, record, out_of_memory) ? RUNTIME_ENTRY_EMPTIED
                                                                                        : FORGOTTEN;
}

/** Whether a link stands where record made a whole file that changes ask something else of. */
static int is_linked_away(const cJSON *record, const cJSON *changes, int *out_of_memory) {
    if (use_of(record) != WHOLE || !spisor_is_link(runtime_entry_place(record), out_of_memory)) {
        return 0;
    }
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        if (runtime_change_repeats(record, change)) {
            return runtime_change_asks_new_content(record, change, out_of_memory);
        }
    }
    return 0;
}

int runtime_entry_step_of(const cJSON *records, const cJSON *record, const cJSON *changes, const char *root,
                          runtime_entry_step *step) {
    int out_of_memory = 0;
    place_state state = AS_LEFT;
    *step = STANDS;
    if (use_of(record) == NOTHING || !is_in_force(record)) {
        return 1;
    }
    place_wish wish = wish_for(record, changes, &out_of_memory);
    if (wish == NOT_WANTED && !out_of_memory &&
        (root == NULL || !runtime_is_within(root, runtime_entry_place(record), &out_of_memory))) {
        return !out_of_memory;
    }
    if (!out_of_memory && is_linked_away(record, changes, &out_of_memory)) {
        *step = RUNTIME_ENTRY_LINKED;
        return !out_of_memory;
    }
    if (out_of_memory || !state_of(records, record, changes, &state)) {
        return 0;
    }
    *step = STEPS[use_of(record)][wish][state];
    if (*step == FORGOTTEN && wish == NOT_WANTED && use_of(record) == MEMBER && gives_back_a_value(records, record)) {
        runtime_entry_kind found = runtime_probe_entry(runtime_entry_place(record));
        out_of_memory = found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
        *step = found == RUNTIME_ENTRY_OTHER ? TAKEN_BACK : FORGOTTEN;
    } else if (*step == FORGOTTEN && wish == NOT_WANTED) {
        *step = is_emptied(records, record, &out_of_memory) ? RUNTIME_ENTRY_EMPTIED : FORGOTTEN;
    } else if (*step == FORGOTTEN) {
        *step = step_for_gone(records, record, changes, &out_of_memory);
    }
    return !out_of_memory;
}

static const char *conflict_of(const cJSON *earlier, const cJSON *change) {
    if (!is_same_place(earlier, change)) {
        return NULL;
    }
    if (use_of(earlier) != use_of(change)) {
        return "the entry wants two things at one path: a file written whole, members or lines set in one, or a folder";
    }
    if (use_of(change) == WHOLE) {
        return "the entry writes one file twice";
    }
    if (is_member_in_member(earlier, change)) {
        return "the entry sets a member of a file and one that lies in it";
    }
    return use_of(change) == MEMBER && sets_the_same(earlier, change) && !runtime_change_repeats(earlier, change)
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

int runtime_remove_abandoned_writes_of(const cJSON *changes) {
    const cJSON *change;
    cJSON_ArrayForEach(change, changes) {
        const char *place = runtime_entry_place(change);
        if (place != NULL && !runtime_remove_abandoned_writes(place)) {
            return 0;
        }
    }
    return 1;
}
