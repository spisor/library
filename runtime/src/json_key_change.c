#include "json_key_change.h"
#include "allocation.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "directory_tree.h"
#include "json_edit.h"
#include "json_reread.h"
#include "json_with_comments.h"
#include "paths.h"
#include "spisor/file.h"
#include "spisor/javascript.h"
#include "spisor/path.h"
#include "json_members.h"

static const char *const unreadable_object = "the file is not a readable JSON object; it was left unchanged";

static void write_note(runtime_change_note *note, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(note->detail, sizeof note->detail, format, arguments);
    va_end(arguments);
}

static runtime_change_step refuse(runtime_change_note *note, const char *reason, const char *path) {
    write_note(note, "%s: %s", reason, path);
    return RUNTIME_CHANGE_REFUSED;
}

static runtime_change_step fail(runtime_change_note *note, const char *reason, const char *path) {
    write_note(note, "%s: %s", reason, path);
    return RUNTIME_CHANGE_FAILED;
}

static const cJSON *key_of(const cJSON *change) {
    return cJSON_GetObjectItemCaseSensitive(change, "key");
}

static const cJSON *value_of(const cJSON *change) {
    return cJSON_GetObjectItemCaseSensitive(change, "value");
}

static int is_string_list(const cJSON *key) {
    if (!cJSON_IsArray(key) || cJSON_GetArraySize(key) == 0) {
        return 0;
    }
    const cJSON *segment;
    cJSON_ArrayForEach(segment, key) {
        if (!cJSON_IsString(segment)) {
            return 0;
        }
    }
    return 1;
}

const char *runtime_json_key_defect(const cJSON *change) {
    const char *file = runtime_json_text(change, "file");
    const cJSON *create = cJSON_GetObjectItemCaseSensitive(change, "create");
    const cJSON *lock = cJSON_GetObjectItemCaseSensitive(change, "lock");
    if (file == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, file)) {
        return "a json-key change needs an absolute file";
    }
    if (!is_string_list(key_of(change))) {
        return "a json-key change needs its key as a non-empty array of strings";
    }
    if (create != NULL && !cJSON_IsBool(create)) {
        return "a json-key change's create is not a boolean";
    }
    if (lock != NULL &&
        (!cJSON_IsString(lock) || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, lock->valuestring))) {
        return "a json-key change's lock is not an absolute file";
    }
    return value_of(change) != NULL ? NULL : "a json-key change needs a value";
}

static cJSON *child_object(cJSON *object, const cJSON *segment) {
    return cJSON_GetObjectItemCaseSensitive(object, segment->valuestring);
}

static cJSON *value_at(cJSON *root, const cJSON *key) {
    int last = cJSON_GetArraySize(key) - 1;
    cJSON *parent = runtime_json_object_at(root, key, last);
    return parent == NULL ? NULL : child_object(parent, cJSON_GetArrayItem(key, last));
}

/** What first_missing_depth answers for a key that a value in the place of an object keeps from being there. */
#define BLOCKED (-2)

/** The depth of the first segment missing on the way to key, -1 when key is present, or BLOCKED. */
static int first_missing_depth(cJSON *root, const cJSON *key) {
    int last = cJSON_GetArraySize(key) - 1;
    cJSON *node = root;
    for (int index = 0; index < last; index++) {
        cJSON *child = child_object(node, cJSON_GetArrayItem(key, index));
        if (child == NULL) {
            return index;
        }
        if (!cJSON_IsObject(child)) {
            return BLOCKED;
        }
        node = child;
    }
    return child_object(node, cJSON_GetArrayItem(key, last)) == NULL ? last : -1;
}

typedef struct file_bytes {
    char *bytes;
    size_t length;
    int out_of_memory;
} file_bytes;

static file_bytes read_bytes(const char *path) {
    file_bytes read = {NULL, 0, 0};
    spisor_read_outcome outcome;
    read.bytes = (char *)spisor_read_file_reporting(path, &read.length, &outcome);
    read.out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return read;
}

/** The JSON object the bytes hold, comments and trailing commas read over; NULL with *state saying why it holds none. */
static cJSON *object_in(const file_bytes *bytes, json_text_state *state) {
    cJSON *root = json_read_with_comments(bytes->bytes, bytes->length, state);
    if (root != NULL && !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        *state = JSON_TEXT_MALFORMED;
        return NULL;
    }
    return root;
}

/** Tells why the file at path was not read as an object. */
static runtime_change_step refuse_unread(json_text_state state, const char *path, runtime_change_note *note) {
    if (state == JSON_TEXT_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    return refuse(note,
                  state == JSON_TEXT_COMMENT_IS_OPEN      ? "a comment in the file is not closed; it was left unchanged"
                  : state == JSON_TEXT_COMMENT_IS_UNCLEAR ? "a comment in the file holds a carriage return alone, which some "
                                                            "programs take for its end; it was left unchanged"
                                                          : unreadable_object,
                  path);
}

static int add_or_replace(cJSON *record, const char *member, cJSON *value) {
    int set = value != NULL && (cJSON_GetObjectItemCaseSensitive(record, member) != NULL
                                    ? cJSON_ReplaceItemInObjectCaseSensitive(record, member, value)
                                    : cJSON_AddItemToObject(record, member, value));
    if (value != NULL && !set) {
        cJSON_Delete(value);
    }
    return set;
}

static int set_digest(cJSON *record, const char *member, const char *bytes, size_t length) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    runtime_change_digest((const uint8_t *)bytes, length, digest);
    return add_or_replace(record, member, cJSON_CreateString(digest));
}

static int digest_is(const cJSON *record, const char *member, const char *bytes, size_t length) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    runtime_change_digest((const uint8_t *)bytes, length, digest);
    const char *recorded = runtime_json_text(record, member);
    return recorded != NULL && strcmp(recorded, digest) == 0;
}

/**
 * @implNote A registration is JSON, so bytes go in as a string only when they are UTF-8 without a NUL;
 * a replaced value that is not is undone through the drift path, which writes it in the file's style.
 */
static int is_storable_text(const char *bytes, size_t length, int *out_of_memory) {
    *out_of_memory = 0;
    if (memchr(bytes, '\0', length) != NULL) {
        return 0;
    }
    size_t decoded_length = 0;
    uint8_t *decoded = spisor_decode_utf8_lossy((const uint8_t *)bytes, length, &decoded_length);
    *out_of_memory = decoded == NULL;
    int same = decoded != NULL && decoded_length == length && memcmp(decoded, bytes, length) == 0;
    spisor_memory_release(decoded);
    return same;
}

/**
 * @implNote What an added member replaces is a comment beside it, which may hold what a user took out of use, and removing
 * the member brings it back as it was. So it is not recorded.
 */
static int set_replaced(cJSON *record, const file_bytes *before, const json_edit_splice *splice) {
    const char *replaced = before->bytes + splice->at;
    int is_added = cJSON_GetObjectItemCaseSensitive(record, "createdFrom") != NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(record, "replaced");
    if (is_added && splice->replaced_length > 0) {
        return 1;
    }
    int out_of_memory;
    if (!is_storable_text(replaced, splice->replaced_length, &out_of_memory)) {
        return !out_of_memory;
    }
    char *copy = spisor_memory_allocate(splice->replaced_length + 1);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, replaced, splice->replaced_length);
    copy[splice->replaced_length] = '\0';
    int set = add_or_replace(record, "replaced", cJSON_CreateString(copy));
    spisor_memory_release(copy);
    return set;
}

static int set_number(cJSON *record, const char *member, double number) {
    return add_or_replace(record, member, cJSON_CreateNumber(number));
}

/** The inverse of the edit: where it was, the bytes it replaced, how many it wrote, and both digests. */
static int set_inverse(cJSON *record, const file_bytes *before, const json_edit_text *edited) {
    return set_number(record, "spliceAt", (double)edited->splice.at) &&
           set_number(record, "writtenLength", (double)edited->splice.written_length) &&
           set_replaced(record, before, &edited->splice) &&
           set_digest(record, "beforeDigest", before->bytes, before->length) &&
           set_digest(record, "after", edited->bytes, edited->length);
}

static int set_what_was_there(cJSON *record, cJSON *root, const cJSON *change, int missing_from) {
    cJSON_DeleteItemFromObjectCaseSensitive(record, "createdFrom");
    cJSON_DeleteItemFromObjectCaseSensitive(record, "previous");
    if (missing_from >= 0) {
        return set_number(record, "createdFrom", missing_from);
    }
    return add_or_replace(record, "previous", cJSON_Duplicate(value_at(root, key_of(change)), 1));
}

/** Tells why an edit of the file at path is not written. */
static runtime_change_step refuse_reread(json_reread_answer reread, const char *path, runtime_change_note *note) {
    return reread == JSON_REREAD_OUT_OF_MEMORY
               ? runtime_change_out_of_memory(note)
               : refuse(note, "the file with the key set would not read as asked; it was left unchanged", path);
}

static runtime_change_step write_edited(const char *path, const json_edit_text *edited, runtime_change_note *note) {
    spisor_status written = spisor_replace_file(path, (const uint8_t *)edited->bytes, edited->length);
    if (written == SPISOR_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    return written == SPISOR_OK ? RUNTIME_CHANGE_DONE : fail(note, "the key could not be written", path);
}

/**
 * Edits the bytes and makes record describe exactly that edit, so a reversal undoes what was written
 * whatever the file held when the change was prepared. edited is freed by the caller.
 */
static runtime_change_step describe_edit(const cJSON *change, cJSON *root, const file_bytes *before, cJSON *record,
                                         json_edit_text *edited, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    int missing_from = first_missing_depth(root, key_of(change));
    if (missing_from == BLOCKED) {
        return refuse(note, "a key on the path is not an object, so the key cannot be set", path);
    }
    json_edit_outcome outcome = json_edit_set(before->bytes, before->length, key_of(change), value_of(change), edited);
    if (outcome == JSON_EDIT_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (outcome != JSON_EDIT_DONE) {
        return refuse(note, unreadable_object, path);
    }
    json_reread_answer reread = json_reread_set(root, key_of(change), value_of(change), edited);
    if (reread != JSON_REREAD_AS_ASKED) {
        return refuse_reread(reread, path, note);
    }
    return set_what_was_there(record, root, change, missing_from) && set_inverse(record, before, edited)
               ? RUNTIME_CHANGE_DONE
               : runtime_change_out_of_memory(note);
}

static cJSON *record_for(const cJSON *change) {
    static const char *const MEMBERS[] = {"file", "key", "value", "lock"};
    return runtime_change_record_with(change, MEMBERS, cJSON_HasObjectItem(change, "lock") ? 4 : 3);
}

static int asks_to_create(const cJSON *change) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "create"));
}

static runtime_change_step record_created(const cJSON *change, cJSON **record, runtime_change_note *note) {
    json_edit_text created = {NULL, 0, {0, 0, 0}};
    if (!json_edit_new_document(key_of(change), value_of(change), &created)) {
        return runtime_change_out_of_memory(note);
    }
    *record = record_for(change);
    int complete = *record != NULL && set_number(*record, "createdFrom", 0) &&
                   cJSON_AddTrueToObject(*record, "created") != NULL &&
                   set_digest(*record, "after", created.bytes, created.length);
    spisor_memory_release(created.bytes);
    if (!complete) {
        cJSON_Delete(*record);
        *record = NULL;
        return runtime_change_out_of_memory(note);
    }
    return RUNTIME_CHANGE_DONE;
}

static runtime_change_step record_edit(const cJSON *change, cJSON *root, const file_bytes *before, cJSON **record,
                                       runtime_change_note *note) {
    *record = record_for(change);
    if (*record == NULL) {
        return runtime_change_out_of_memory(note);
    }
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    runtime_change_step step = describe_edit(change, root, before, *record, &edited, note);
    spisor_memory_release(edited.bytes);
    if (step != RUNTIME_CHANGE_DONE) {
        cJSON_Delete(*record);
        *record = NULL;
    }
    return step;
}

static runtime_change_step prepare_existing(const cJSON *change, const file_bytes *before, cJSON **record,
                                            runtime_change_note *note) {
    json_text_state state;
    cJSON *root = object_in(before, &state);
    if (root == NULL) {
        return refuse_unread(state, runtime_json_text(change, "file"), note);
    }
    const cJSON *current = value_at(root, key_of(change));
    runtime_change_step step = current != NULL && cJSON_Compare(current, value_of(change), 1)
                                   ? RUNTIME_CHANGE_UNNEEDED
                                   : record_edit(change, root, before, record, note);
    cJSON_Delete(root);
    return step;
}

runtime_change_step runtime_json_key_prepare(const cJSON *change, cJSON **record, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    file_bytes before = read_bytes(path);
    if (before.out_of_memory) {
        return runtime_change_out_of_memory(note);
    }
    if (before.bytes == NULL) {
        runtime_entry_kind found = runtime_probe_entry(path);
        if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
            return runtime_change_out_of_memory(note);
        }
        if (found == RUNTIME_ENTRY_MISSING && asks_to_create(change)) {
            return record_created(change, record, note);
        }
        return found == RUNTIME_ENTRY_MISSING ? refuse(note, "the JSON file does not exist", path)
                                              : refuse(note, unreadable_object, path);
    }
    runtime_change_step step = prepare_existing(change, &before, record, note);
    spisor_memory_release(before.bytes);
    return step;
}

/** Records the created file's digest before it creates the file, so memory running out never leaves it created. */
static runtime_change_step perform_created(const cJSON *change, cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    json_edit_text created = {NULL, 0, {0, 0, 0}};
    if (!json_edit_new_document(key_of(change), value_of(change), &created)) {
        return runtime_change_out_of_memory(note);
    }
    int recorded = set_digest(record, "after", created.bytes, created.length);
    runtime_entry_outcome made = recorded
                                     ? runtime_create_new_file(path, (const uint8_t *)created.bytes, created.length, 0)
                                     : RUNTIME_ENTRY_FAILED;
    spisor_memory_release(created.bytes);
    if (!recorded || made == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (made == RUNTIME_ENTRY_EXISTS) {
        return refuse(note, "something already exists where the JSON file would be created; it was left unchanged",
                      path);
    }
    if (made != RUNTIME_ENTRY_DONE) {
        return fail(note, "the JSON file could not be created (does its directory exist?)", path);
    }
    return RUNTIME_CHANGE_DONE;
}

/** Validates, edits and writes the one buffer read, and records the edit made to it. */
static runtime_change_step perform_edit(const cJSON *change, cJSON *record, const file_bytes *current,
                                        runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    json_text_state state;
    cJSON *root = object_in(current, &state);
    if (root == NULL) {
        return refuse_unread(state, path, note);
    }
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    runtime_change_step step = describe_edit(change, root, current, record, &edited, note);
    cJSON_Delete(root);
    if (step == RUNTIME_CHANGE_DONE) {
        step = write_edited(path, &edited, note);
    }
    spisor_memory_release(edited.bytes);
    return step;
}

runtime_change_step runtime_json_key_perform(const cJSON *change, cJSON *record, runtime_change_note *note) {
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "created"))) {
        return perform_created(change, record, note);
    }
    file_bytes current = read_bytes(runtime_json_text(change, "file"));
    if (current.bytes == NULL) {
        return current.out_of_memory ? runtime_change_out_of_memory(note)
                                     : fail(note, "the JSON file could not be read", runtime_json_text(change, "file"));
    }
    runtime_change_step step = perform_edit(change, record, &current, note);
    spisor_memory_release(current.bytes);
    return step;
}

runtime_change_presence runtime_json_key_is_on_disk(const cJSON *record) {
    json_text_state state = JSON_TEXT_MALFORMED;
    file_bytes bytes = read_bytes(runtime_json_text(record, "file"));
    cJSON *root = bytes.bytes == NULL ? NULL : object_in(&bytes, &state);
    const cJSON *current = root == NULL ? NULL : value_at(root, key_of(record));
    int on_disk = current != NULL && cJSON_Compare(current, value_of(record), 1);
    cJSON_Delete(root);
    spisor_memory_release(bytes.bytes);
    if (bytes.out_of_memory || state == JSON_TEXT_OUT_OF_MEMORY) {
        return RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY;
    }
    return on_disk ? RUNTIME_CHANGE_PRESENT : RUNTIME_CHANGE_ABSENT;
}

int runtime_json_key_is_taken_out(const cJSON *record, int *out_of_memory) {
    json_text_state state = JSON_TEXT_MALFORMED;
    file_bytes bytes = read_bytes(runtime_json_text(record, "file"));
    cJSON *root = bytes.bytes == NULL ? NULL : object_in(&bytes, &state);
    int is_taken_out = root != NULL && value_at(root, key_of(record)) == NULL;
    cJSON_Delete(root);
    spisor_memory_release(bytes.bytes);
    *out_of_memory = bytes.out_of_memory || state == JSON_TEXT_OUT_OF_MEMORY;
    return is_taken_out;
}

static void key_text(const cJSON *key, char *text, size_t size) {
    size_t used = 0;
    text[0] = '\0';
    const cJSON *segment;
    cJSON_ArrayForEach(segment, key) {
        int wrote = snprintf(text + used, size - used, "%s%s", used == 0 ? "" : ".", segment->valuestring);
        if (wrote < 0 || (size_t)wrote >= size - used) {
            return;
        }
        used += (size_t)wrote;
    }
}

void runtime_json_key_name(const cJSON *record, char *name, size_t size) {
    key_text(key_of(record), name, size);
}

/** Writes the recorded value into current, which root is read from; the record keeps describing the first edit. */
static runtime_change_step set_again_in(const cJSON *record, const cJSON *root, const file_bytes *current,
                                        runtime_change_note *note) {
    const char *path = runtime_json_text(record, "file");
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    json_edit_outcome outcome =
        json_edit_set(current->bytes, current->length, key_of(record), value_of(record), &edited);
    if (outcome != JSON_EDIT_DONE) {
        return outcome == JSON_EDIT_OUT_OF_MEMORY
                   ? runtime_change_out_of_memory(note)
                   : refuse(note, "a key on the path is not an object, so the key cannot be set", path);
    }
    json_reread_answer reread = json_reread_set(root, key_of(record), value_of(record), &edited);
    runtime_change_step step = reread == JSON_REREAD_AS_ASKED ? write_edited(path, &edited, note)
                                                              : refuse_reread(reread, path, note);
    spisor_memory_release(edited.bytes);
    return step;
}

runtime_change_step runtime_json_key_set_again(const cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "file");
    file_bytes current = read_bytes(path);
    if (current.bytes == NULL) {
        return current.out_of_memory ? runtime_change_out_of_memory(note)
                                     : fail(note, "the JSON file could not be read", path);
    }
    json_text_state state;
    cJSON *root = object_in(&current, &state);
    runtime_change_step step =
        root == NULL ? refuse_unread(state, path, note) : set_again_in(record, root, &current, note);
    cJSON_Delete(root);
    spisor_memory_release(current.bytes);
    return step;
}

static runtime_change_reversal drifted_key(const cJSON *record, const char *why, runtime_change_note *note) {
    char key[512];
    key_text(key_of(record), key, sizeof key);
    write_note(note, "the key %s in %s %s; it was left", key, runtime_json_text(record, "file"), why);
    return RUNTIME_CHANGE_DRIFTED;
}

static runtime_change_reversal not_reversed(const cJSON *record, runtime_change_note *note) {
    write_note(note, "the key's previous state could not be written back to %s", runtime_json_text(record, "file"));
    return RUNTIME_CHANGE_NOT_REVERSED;
}

static runtime_change_reversal reversal_out_of_memory(runtime_change_note *note) {
    write_note(note, "memory ran out");
    return RUNTIME_CHANGE_REVERSAL_OUT_OF_MEMORY;
}

static int is_created(const cJSON *record) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "created"));
}

/** Whether the file is the one the host created; a link in its place is the user's, and is written through. */
static int is_created_file_there(const cJSON *record, int *out_of_memory) {
    *out_of_memory = 0;
    return is_created(record) && !spisor_is_link(runtime_json_text(record, "file"), out_of_memory) && !*out_of_memory;
}

static runtime_change_reversal remove_created_file(const cJSON *record, runtime_change_note *note) {
    runtime_entry_outcome removed = runtime_remove_file_entry(runtime_json_text(record, "file"));
    if (removed == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    return removed == RUNTIME_ENTRY_DONE ? RUNTIME_CHANGE_REVERSED : not_reversed(record, note);
}

static runtime_change_reversal write_back(const cJSON *record, const json_edit_text *restored,
                                          runtime_change_note *note) {
    spisor_status written =
        spisor_replace_file(runtime_json_text(record, "file"), (const uint8_t *)restored->bytes, restored->length);
    if (written == SPISOR_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    return written == SPISOR_OK ? RUNTIME_CHANGE_REVERSED : not_reversed(record, note);
}

static int number_of(const cJSON *record, const char *member, size_t *number) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(record, member);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0) {
        return 0;
    }
    *number = (size_t)item->valuedouble;
    return 1;
}

/** The file before the change, by undoing the recorded splice; 0 unless that lands exactly on the pre-image. */
static int undo_splice(const cJSON *record, const file_bytes *current, json_edit_text *restored) {
    const char *replaced = runtime_json_text(record, "replaced");
    size_t at = 0;
    size_t written = 0;
    if (replaced == NULL || !number_of(record, "spliceAt", &at) || !number_of(record, "writtenLength", &written) ||
        !json_edit_splice_text(current->bytes, current->length, at, written, replaced, strlen(replaced), restored)) {
        return 0;
    }
    if (digest_is(record, "beforeDigest", restored->bytes, restored->length)) {
        return 1;
    }
    spisor_memory_release(restored->bytes);
    restored->bytes = NULL;
    return 0;
}

/** The previous value's own bytes as the file held them, or failing that the value written in place. */
static json_edit_outcome restore_previous(const cJSON *record, const file_bytes *current, json_edit_text *edited) {
    const char *replaced = runtime_json_text(record, "replaced");
    if (replaced != NULL) {
        return json_edit_replace_value(current->bytes, current->length, key_of(record), replaced, strlen(replaced),
                                       edited);
    }
    return json_edit_set(current->bytes, current->length, key_of(record),
                         cJSON_GetObjectItemCaseSensitive(record, "previous"), edited);
}

static int created_from(const cJSON *record) {
    const cJSON *depth = cJSON_GetObjectItemCaseSensitive(record, "createdFrom");
    return cJSON_IsNumber(depth) ? depth->valueint : cJSON_GetArraySize(key_of(record)) - 1;
}

static runtime_change_reversal write_undone(const cJSON *record, const file_bytes *current,
                                            const json_edit_text *edited, runtime_change_note *note) {
    int out_of_memory_looking = 0;
    if (json_edit_is_empty_object(edited->bytes, edited->length) &&
        is_created_file_there(record, &out_of_memory_looking)) {
        return remove_created_file(record, note);
    }
    if (out_of_memory_looking) {
        return reversal_out_of_memory(note);
    }
    if (edited->length == current->length && memcmp(edited->bytes, current->bytes, current->length) == 0) {
        return RUNTIME_CHANGE_REVERSED;
    }
    return write_back(record, edited, note);
}

static runtime_change_reversal write_undone_when_it_reads(const cJSON *record, const file_bytes *current,
                                                          json_reread_answer reread, const json_edit_text *edited,
                                                          runtime_change_note *note) {
    switch (reread) {
        case JSON_REREAD_AS_ASKED:
            return write_undone(record, current, edited, note);
        case JSON_REREAD_OUT_OF_MEMORY:
            return reversal_out_of_memory(note);
        default:
            return drifted_key(record, "cannot be undone without harm to the rest of the file", note);
    }
}

/** Undoes only the change's own member in the bytes as they now are: the value put back, or the member removed. */
static runtime_change_reversal undo_member(const cJSON *record, const cJSON *root, const file_bytes *current,
                                           runtime_change_note *note) {
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(record, "previous");
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    json_edit_outcome outcome =
        previous != NULL
            ? restore_previous(record, current, &edited)
            : json_edit_remove(current->bytes, current->length, key_of(record), created_from(record), &edited);
    if (outcome != JSON_EDIT_DONE) {
        return outcome == JSON_EDIT_OUT_OF_MEMORY
                   ? reversal_out_of_memory(note)
                   : drifted_key(record, "cannot be taken out of the file as it is", note);
    }
    json_reread_answer reread = previous != NULL
                                    ? json_reread_set(root, key_of(record), previous, &edited)
                                    : json_reread_removal(root, key_of(record), created_from(record), &edited);
    runtime_change_reversal reversal = write_undone_when_it_reads(record, current, reread, &edited, note);
    spisor_memory_release(edited.bytes);
    return reversal;
}

/** Sets the previous value again where the user took the host's out, since it was kept to come back. */
static runtime_change_reversal give_back(const cJSON *record, const cJSON *root, const file_bytes *current,
                                         runtime_change_note *note) {
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(record, "previous");
    json_edit_text edited = {NULL, 0, {0, 0, 0}};
    json_edit_outcome outcome = json_edit_set(current->bytes, current->length, key_of(record), previous, &edited);
    if (outcome != JSON_EDIT_DONE) {
        return outcome == JSON_EDIT_OUT_OF_MEMORY ? reversal_out_of_memory(note)
                                                  : drifted_key(record, "has no place", note);
    }
    json_reread_answer reread = json_reread_set(root, key_of(record), previous, &edited);
    runtime_change_reversal reversal = write_undone_when_it_reads(record, current, reread, &edited, note);
    spisor_memory_release(edited.bytes);
    return reversal;
}

static runtime_change_reversal reverse_drifted_file(const cJSON *record, const file_bytes *current,
                                                    runtime_change_note *note) {
    json_text_state state;
    cJSON *root = object_in(current, &state);
    if (state == JSON_TEXT_OUT_OF_MEMORY) {
        write_note(note, "memory ran out");
        return RUNTIME_CHANGE_REVERSAL_OUT_OF_MEMORY;
    }
    if (root == NULL) {
        return drifted_key(record, "is in a file that is no longer readable JSON", note);
    }
    const cJSON *now = value_at(root, key_of(record));
    const cJSON *previous = cJSON_GetObjectItemCaseSensitive(record, "previous");
    runtime_change_reversal reversal;
    if (now != NULL && cJSON_Compare(now, value_of(record), 1)) {
        reversal = undo_member(record, root, current, note);
    } else if (previous == NULL && first_missing_depth(root, key_of(record)) == BLOCKED) {
        reversal = RUNTIME_CHANGE_REVERSED;
    } else if (now == NULL) {
        reversal = previous == NULL ? undo_member(record, root, current, note)
                                    : give_back(record, root, current, note);
    } else if (now != NULL && previous != NULL && cJSON_Compare(now, previous, 1)) {
        reversal = RUNTIME_CHANGE_REVERSED;
    } else {
        reversal = drifted_key(record, "no longer holds the value the host set", note);
    }
    cJSON_Delete(root);
    return reversal;
}

static runtime_change_reversal reverse_missing_file(const cJSON *record, runtime_change_note *note) {
    runtime_entry_kind found = runtime_probe_entry(runtime_json_text(record, "file"));
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (found != RUNTIME_ENTRY_MISSING) {
        return drifted_key(record, "is in a file that is no longer readable JSON", note);
    }
    return is_created(record) ? RUNTIME_CHANGE_REVERSED : drifted_key(record, "is gone with its file", note);
}

/**
 * @implNote The exact path rewrites the file only when its bytes are the ones the change wrote and
 * undoing the splice lands on the pre-image's digest, so it can never put back anything else.
 */
static runtime_change_reversal reverse_present_file(const cJSON *record, const file_bytes *current,
                                                    runtime_change_note *note) {
    if (!digest_is(record, "after", current->bytes, current->length)) {
        return reverse_drifted_file(record, current, note);
    }
    int out_of_memory_looking;
    if (is_created_file_there(record, &out_of_memory_looking)) {
        return remove_created_file(record, note);
    }
    if (out_of_memory_looking) {
        return reversal_out_of_memory(note);
    }
    json_edit_text restored = {NULL, 0, {0, 0, 0}};
    runtime_change_reversal reversal = undo_splice(record, current, &restored) ? write_back(record, &restored, note)
                                                                                : reverse_drifted_file(record, current,
                                                                                                       note);
    spisor_memory_release(restored.bytes);
    return reversal;
}

runtime_change_reversal runtime_json_key_reverse(const cJSON *record, runtime_change_note *note) {
    file_bytes current = read_bytes(runtime_json_text(record, "file"));
    if (current.out_of_memory) {
        return reversal_out_of_memory(note);
    }
    if (current.bytes == NULL) {
        return reverse_missing_file(record, note);
    }
    runtime_change_reversal reversal = reverse_present_file(record, &current, note);
    spisor_memory_release(current.bytes);
    return reversal;
}
