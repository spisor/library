#include "change_kinds.h"
#include "allocation.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "directory_tree.h"
#include "file_stream.h"
#include "json_key_change.h"
#include "lock_file_removal.h"
#include "path_entry.h"
#include "paths.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "path_separator.h"
#include "json_members.h"

typedef struct text_buffer {
    char *bytes;
    size_t length;
    int out_of_memory;
} text_buffer;

typedef struct line_span {
    size_t start;
    size_t end;
    int found;
} line_span;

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

static int is_kind(const cJSON *change, const char *kind) {
    const char *actual = runtime_json_text(change, "kind");
    return actual != NULL && strcmp(actual, kind) == 0;
}

static int is_absolute_member(const cJSON *change, const char *member) {
    const char *path = runtime_json_text(change, member);
    return path != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, path);
}

static int add_copy(cJSON *target, const cJSON *source, const char *member) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(source, member);
    cJSON *copy = item == NULL ? NULL : cJSON_Duplicate(item, 1);
    if (copy != NULL && !cJSON_AddItemToObject(target, member, copy)) {
        cJSON_Delete(copy);
        copy = NULL;
    }
    return copy != NULL;
}

static int is_single_line(const char *line) {
    return line != NULL && line[0] != '\0' && strchr(line, '\n') == NULL && strchr(line, '\r') == NULL;
}

static const char *file_defect(const cJSON *change) {
    const cJSON *executable = cJSON_GetObjectItemCaseSensitive(change, "executable");
    int has_content = cJSON_IsString(cJSON_GetObjectItemCaseSensitive(change, "content"));
    int has_source = cJSON_GetObjectItemCaseSensitive(change, "source") != NULL;
    if (!is_absolute_member(change, "path")) {
        return "a file change needs an absolute path";
    }
    if (has_content == has_source || (has_source && !is_absolute_member(change, "source"))) {
        return "a file change needs either its content as a string or an absolute source file to copy";
    }
    return executable == NULL || cJSON_IsBool(executable) ? NULL : "a file change's executable is not a boolean";
}

static const char *moved_file_defect(const cJSON *change) {
    const cJSON *stays = cJSON_GetObjectItemCaseSensitive(change, "stays");
    if (!is_absolute_member(change, "path") || !is_absolute_member(change, "aside")) {
        return "a moved-file change needs an absolute path and an absolute aside to move it to";
    }
    return stays == NULL || cJSON_IsBool(stays) ? NULL : "a moved-file change's stays is not a boolean";
}

static const char *profile_line_defect(const cJSON *change) {
    const cJSON *create = cJSON_GetObjectItemCaseSensitive(change, "create");
    if (!is_absolute_member(change, "file")) {
        return "a profile-line change needs an absolute file";
    }
    if (create != NULL && !cJSON_IsBool(create)) {
        return "a profile-line change's create is not a boolean";
    }
    return is_single_line(runtime_json_text(change, "line")) ? NULL : "a profile-line change needs one non-empty line";
}

static const char *path_entry_defect(const cJSON *change) {
    if (!is_absolute_member(change, "directory")) {
        return "a path-entry change needs an absolute directory";
    }
    if (!is_absolute_member(change, "home")) {
        return "a path-entry change needs the user's home as an absolute path";
    }
    const cJSON *shell = cJSON_GetObjectItemCaseSensitive(change, "shell");
    if (shell != NULL && !cJSON_IsString(shell)) {
        return "a path-entry change's shell is not a string";
    }
    if (cJSON_GetObjectItemCaseSensitive(change, "place") != NULL && !is_absolute_member(change, "place")) {
        return "a path-entry change's place is not an absolute folder";
    }
    return runtime_path_entry_defect(runtime_json_text(change, "directory"));
}

const char *runtime_change_defect(const cJSON *change) {
    if (!cJSON_IsObject(change)) {
        return "the change is not an object";
    }
    if (is_kind(change, "file")) {
        return file_defect(change);
    }
    if (is_kind(change, "moved-file")) {
        return moved_file_defect(change);
    }
    if (is_kind(change, "directory")) {
        return is_absolute_member(change, "path") ? NULL : "a directory change needs an absolute path";
    }
    if (is_kind(change, "json-key")) {
        return runtime_json_key_defect(change);
    }
    if (is_kind(change, "profile-line")) {
        return profile_line_defect(change);
    }
    if (is_kind(change, "path-entry")) {
        return path_entry_defect(change);
    }
    return "the change's kind is not one runtime can record (file, moved-file, directory, json-key, profile-line, "
           "path-entry)";
}

int runtime_change_is_shared(const char *kind) {
    return kind != NULL &&
           (strcmp(kind, "directory") == 0 || strcmp(kind, "profile-line") == 0 || strcmp(kind, "path-entry") == 0);
}

static int same_member(const cJSON *left, const cJSON *right, const char *member) {
    const char *left_text = runtime_json_text(left, member);
    const char *right_text = runtime_json_text(right, member);
    return left_text != NULL && right_text != NULL && strcmp(left_text, right_text) == 0;
}

static int is_root(const char *path, size_t length) {
    if (RUNTIME_HOST_IS_WINDOWS && length == 3 && path[1] == ':') {
        return 1;
    }
    return length == 1;
}

char *runtime_change_normal_path(const char *path) {
    const char *segments[1] = {path};
    char *joined = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 1);
    if (joined == NULL) {
        return NULL;
    }
    size_t length = strlen(joined);
    while (length > 1 && spisor_is_host_separator(joined[length - 1]) && !is_root(joined, length)) {
        joined[--length] = '\0';
    }
    return joined;
}

static int same_path_member(const cJSON *left, const cJSON *right, const char *member) {
    return runtime_change_paths_equal(runtime_json_text(left, member), runtime_json_text(right, member));
}

/** Whether both name one place, or neither names any: a path-entry with no place goes to the user's own PATH. */
static int same_optional_path_member(const cJSON *left, const cJSON *right, const char *member) {
    const char *left_path = runtime_json_text(left, member);
    const char *right_path = runtime_json_text(right, member);
    return left_path == NULL || right_path == NULL ? left_path == right_path
                                                   : runtime_change_paths_equal(left_path, right_path);
}

static int normalize_member(cJSON *change, const char *member) {
    const char *path = runtime_json_text(change, member);
    if (path == NULL) {
        return 1;
    }
    char *normal = runtime_change_normal_path(path);
    cJSON *value = normal == NULL ? NULL : cJSON_CreateString(normal);
    spisor_memory_release(normal);
    int replaced = value != NULL && cJSON_ReplaceItemInObjectCaseSensitive(change, member, value);
    if (value != NULL && !replaced) {
        cJSON_Delete(value);
    }
    return replaced;
}

cJSON *runtime_change_normalized(const cJSON *change) {
    cJSON *copy = cJSON_Duplicate(change, 1);
    int normal = copy != NULL && normalize_member(copy, "path") && normalize_member(copy, "aside") &&
                 normalize_member(copy, "file") && normalize_member(copy, "lock") &&
                 normalize_member(copy, "directory") && normalize_member(copy, "home") &&
                 normalize_member(copy, "place") && normalize_member(copy, "source");
    if (copy != NULL && !normal) {
        cJSON_Delete(copy);
        copy = NULL;
    }
    return copy;
}

int runtime_change_same_target(const cJSON *left, const cJSON *right) {
    if (!same_member(left, right, "kind")) {
        return 0;
    }
    if (is_kind(left, "directory")) {
        return same_path_member(left, right, "path");
    }
    if (is_kind(left, "profile-line")) {
        return same_path_member(left, right, "file") && same_member(left, right, "line");
    }
    if (is_kind(left, "path-entry")) {
        return same_path_member(left, right, "directory") && same_optional_path_member(left, right, "place") &&
               (RUNTIME_HOST_IS_WINDOWS || same_path_member(left, right, "home"));
    }
    return 0;
}

int runtime_change_repeats(const cJSON *record, const cJSON *change) {
    if (!same_member(record, change, "kind")) {
        return 0;
    }
    if (is_kind(change, "file")) {
        return same_path_member(record, change, "path");
    }
    if (is_kind(change, "moved-file")) {
        return same_path_member(record, change, "path") && same_path_member(record, change, "aside");
    }
    if (is_kind(change, "json-key")) {
        return same_path_member(record, change, "file") &&
               cJSON_Compare(cJSON_GetObjectItemCaseSensitive(record, "key"),
                             cJSON_GetObjectItemCaseSensitive(change, "key"), 1) &&
               cJSON_Compare(cJSON_GetObjectItemCaseSensitive(record, "value"),
                             cJSON_GetObjectItemCaseSensitive(change, "value"), 1);
    }
    return runtime_change_same_target(record, change);
}

cJSON *runtime_change_record_with(const cJSON *change, const char *const *members, size_t count) {
    cJSON *record = cJSON_CreateObject();
    for (size_t index = 0; record != NULL && index < count; index++) {
        if (!add_copy(record, change, members[index])) {
            cJSON_Delete(record);
            record = NULL;
        }
    }
    return record;
}

runtime_change_step runtime_change_out_of_memory(runtime_change_note *note) {
    write_note(note, "memory ran out");
    return RUNTIME_CHANGE_OUT_OF_MEMORY;
}

static runtime_change_reversal reversal_out_of_memory(runtime_change_note *note) {
    write_note(note, "memory ran out");
    return RUNTIME_CHANGE_REVERSAL_OUT_OF_MEMORY;
}

void runtime_change_digest(const uint8_t *bytes, size_t length, char digest[RUNTIME_CHANGE_DIGEST_SIZE]) {
    uint64_t hash = 14695981039346656037ull;
    for (size_t index = 0; index < length; index++) {
        hash = (hash ^ bytes[index]) * 1099511628211ull;
    }
    snprintf(digest, RUNTIME_CHANGE_DIGEST_SIZE, "fnv1a64:%016llx", (unsigned long long)hash);
}

typedef struct file_bytes {
    uint8_t *bytes;
    size_t length;
    int out_of_memory;
} file_bytes;

/** The bytes a file change asks for: its content, or what its source file holds; bytes is NULL when unreadable. */
static file_bytes bytes_asked_for(const cJSON *change) {
    file_bytes asked = {NULL, 0, 0};
    const char *content = runtime_json_text(change, "content");
    if (content == NULL) {
        spisor_read_outcome outcome;
        asked.bytes = spisor_read_file_reporting(runtime_json_text(change, "source"), &asked.length, &outcome);
        asked.out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
        return asked;
    }
    asked.length = strlen(content);
    asked.bytes = spisor_memory_allocate(asked.length + 1);
    asked.out_of_memory = asked.bytes == NULL;
    if (asked.bytes != NULL) {
        memcpy(asked.bytes, content, asked.length + 1);
    }
    return asked;
}

static runtime_change_step unread_source(const file_bytes *asked, const cJSON *change, runtime_change_note *note,
                                         const char *detail) {
    return asked->out_of_memory ? runtime_change_out_of_memory(note)
                                : refuse(note, detail, runtime_json_text(change, "source"));
}

/** Sets the text member name of record to value; 0 when memory runs out. */
static int set_text(cJSON *record, const char *name, const char *value) {
    cJSON *text = cJSON_CreateString(value);
    int set = text != NULL && (cJSON_GetObjectItemCaseSensitive(record, name) != NULL
                                   ? cJSON_ReplaceItemInObjectCaseSensitive(record, name, text)
                                   : cJSON_AddItemToObject(record, name, text));
    if (text != NULL && !set) {
        cJSON_Delete(text);
    }
    return set;
}

static int is_executable(const cJSON *change) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "executable"));
}

/** Has record say what the file holds once change is written: its digest, and whether it may be run. */
static int set_written(cJSON *record, const cJSON *change, const file_bytes *asked) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    runtime_change_digest(asked->bytes, asked->length, digest);
    cJSON_DeleteItemFromObjectCaseSensitive(record, "writing");
    cJSON_DeleteItemFromObjectCaseSensitive(record, "executable");
    return set_text(record, "digest", digest) &&
           (!is_executable(change) || cJSON_AddTrueToObject(record, "executable") != NULL);
}

static runtime_change_step prepare_file(const cJSON *change, cJSON **record, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (found != RUNTIME_ENTRY_MISSING) {
        return refuse(note, "something already exists where the file would be created; it was left unchanged", path);
    }
    file_bytes asked = bytes_asked_for(change);
    if (asked.bytes == NULL) {
        return unread_source(&asked, change, note, "the file to copy cannot be read");
    }
    static const char *const members[] = {"path", RUNTIME_CHANGE_IS_LOCK};
    *record = runtime_change_record_with(change, members, runtime_change_is_lock_file(change) ? 2 : 1);
    if (*record != NULL && !set_written(*record, change, &asked)) {
        cJSON_Delete(*record);
        *record = NULL;
    }
    spisor_memory_release(asked.bytes);
    return *record != NULL ? RUNTIME_CHANGE_DONE : runtime_change_out_of_memory(note);
}

/** Whether the file change copies from is there, held by another process when it still cannot be read. */
static int source_is_present(const cJSON *change) {
    const char *source = runtime_json_text(change, "source");
    return source != NULL && runtime_probe_entry(source) == RUNTIME_ENTRY_OTHER;
}

int runtime_change_asks_other_bytes(const cJSON *record, const cJSON *change, int *out_of_memory) {
    *out_of_memory = 0;
    if (!is_kind(record, "file") || !is_kind(change, "file")) {
        return 0;
    }
    file_bytes asked = bytes_asked_for(change);
    if (asked.bytes == NULL) {
        *out_of_memory = asked.out_of_memory;
        return !asked.out_of_memory && !source_is_present(change);
    }
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    runtime_change_digest(asked.bytes, asked.length, digest);
    spisor_memory_release(asked.bytes);
    const char *recorded = runtime_json_text(record, "digest");
    return recorded == NULL || strcmp(recorded, digest) != 0 || runtime_json_text(record, "writing") != NULL;
}

int runtime_change_asks_new_content(const cJSON *record, const cJSON *change, int *out_of_memory) {
    return runtime_change_asks_other_bytes(record, change, out_of_memory) ||
           (!*out_of_memory && is_kind(record, "file") && is_kind(change, "file") &&
            is_executable(record) != is_executable(change));
}

int runtime_change_is_as_written(const cJSON *record, int *out_of_memory) {
    static const char *const names[] = {"digest", "writing"};
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(runtime_json_text(record, "path"), &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    if (bytes == NULL) {
        return 0;
    }
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    runtime_change_digest(bytes, length, digest);
    spisor_memory_release(bytes);
    for (size_t index = 0; index < 2; index++) {
        const char *written = runtime_json_text(record, names[index]);
        if (written != NULL && strcmp(written, digest) == 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_change_note_writing(cJSON *record, const char *digest) {
    return set_text(record, "writing", digest);
}

/** @implNote A change of the right to run the file alone notes nothing, so its content is not taken for unfinished. */
runtime_change_step runtime_change_begin_rewrite(const cJSON *change, cJSON *record, runtime_change_note *note) {
    char digest[RUNTIME_CHANGE_DIGEST_SIZE];
    int out_of_memory = 0;
    if (!runtime_change_asks_other_bytes(record, change, &out_of_memory)) {
        return out_of_memory ? runtime_change_out_of_memory(note) : RUNTIME_CHANGE_DONE;
    }
    file_bytes asked = bytes_asked_for(change);
    if (asked.bytes == NULL) {
        return unread_source(&asked, change, note, "the file to copy cannot be read");
    }
    runtime_change_digest(asked.bytes, asked.length, digest);
    spisor_memory_release(asked.bytes);
    return runtime_change_note_writing(record, digest) ? RUNTIME_CHANGE_DONE : runtime_change_out_of_memory(note);
}

/** The executable of write_content for a file whose rights stay as they are. */
#define RIGHTS_AS_THEY_ARE (-1)

static runtime_entry_outcome write_content(const char *path, const file_bytes *asked, int executable) {
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return RUNTIME_ENTRY_OUT_OF_MEMORY;
    }
    if (found == RUNTIME_ENTRY_MISSING) {
        return runtime_create_new_file(path, asked->bytes, asked->length, executable > 0);
    }
    int out_of_memory_asking = 0;
    if (found != RUNTIME_ENTRY_OTHER || spisor_is_link(path, &out_of_memory_asking)) {
        return RUNTIME_ENTRY_KEPT;
    }
    spisor_status written =
        out_of_memory_asking ? SPISOR_OUT_OF_MEMORY : spisor_replace_file(path, asked->bytes, asked->length);
    if (written != SPISOR_OK) {
        return written == SPISOR_OUT_OF_MEMORY ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_FAILED;
    }
    int is_set = executable == RIGHTS_AS_THEY_ARE || runtime_set_executable(path, executable);
    return is_set ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
}

/** Writes asked over the file record made, or only sets the right to run it when nothing else is asked for. */
static runtime_entry_outcome write_asked(const cJSON *change, const cJSON *record, const file_bytes *asked,
                                         int is_other_content) {
    const char *path = runtime_json_text(change, "path");
    if (!is_other_content) {
        int out_of_memory = 0;
        if (spisor_is_link(path, &out_of_memory) || out_of_memory) {
            return out_of_memory ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_KEPT;
        }
        return runtime_set_executable(path, is_executable(change)) ? RUNTIME_ENTRY_DONE : RUNTIME_ENTRY_FAILED;
    }
    runtime_entry_kind found = runtime_probe_entry(path);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return RUNTIME_ENTRY_OUT_OF_MEMORY;
    }
    int is_as_before = found != RUNTIME_ENTRY_MISSING && is_executable(record) == is_executable(change);
    return write_content(path, asked, is_as_before ? RIGHTS_AS_THEY_ARE : is_executable(change));
}

runtime_change_step runtime_change_rewrite(const cJSON *change, cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    int out_of_memory = 0;
    int is_other_content = runtime_change_asks_other_bytes(record, change, &out_of_memory);
    file_bytes asked = bytes_asked_for(change);
    if (asked.bytes == NULL || out_of_memory) {
        spisor_memory_release(asked.bytes);
        return out_of_memory ? runtime_change_out_of_memory(note)
                             : unread_source(&asked, change, note, "the file to copy cannot be read");
    }
    cJSON *before = cJSON_Duplicate(record, 1);
    int is_ready = before != NULL && set_written(record, change, &asked);
    runtime_entry_outcome written = is_ready ? write_asked(change, before, &asked, is_other_content)
                                             : RUNTIME_ENTRY_OUT_OF_MEMORY;
    cJSON_Delete(before);
    spisor_memory_release(asked.bytes);
    if (written == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (written == RUNTIME_ENTRY_KEPT || written == RUNTIME_ENTRY_EXISTS) {
        return refuse(note, "a directory or link now stands where the host's file was; it was left unchanged", path);
    }
    return written == RUNTIME_ENTRY_DONE ? RUNTIME_CHANGE_DONE
                                         : fail(note, "the host's file could not be rewritten", path);
}

static runtime_change_step perform_file(const cJSON *change, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    int executable = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "executable"));
    file_bytes asked = bytes_asked_for(change);
    if (asked.bytes == NULL) {
        return asked.out_of_memory
                   ? runtime_change_out_of_memory(note)
                   : fail(note, "the file to copy could not be read", runtime_json_text(change, "source"));
    }
    runtime_entry_outcome created = runtime_create_new_file(path, asked.bytes, asked.length, executable);
    spisor_memory_release(asked.bytes);
    if (created == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (created == RUNTIME_ENTRY_EXISTS) {
        return refuse(note, "something already exists where the file would be created; it was left unchanged", path);
    }
    if (created != RUNTIME_ENTRY_DONE) {
        return fail(note, "the file could not be created (does its directory exist?)", path);
    }
    return RUNTIME_CHANGE_DONE;
}

/** Whether the file at path can be read; 0 with *out_of_memory set when memory ran out. */
static int can_be_read(const char *path, int *out_of_memory) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    int is_read = bytes != NULL;
    spisor_memory_release(bytes);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return is_read;
}

/** Whether the file record made may be deleted; else *reversal and note say what became of it instead. */
static int is_deletable(const cJSON *record, runtime_change_reversal *reversal, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "path");
    int out_of_memory = 0;
    int is_linked = spisor_is_link(path, &out_of_memory);
    runtime_entry_kind found = runtime_probe_entry(path);
    out_of_memory = out_of_memory || found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY;
    if (!out_of_memory &&
        (is_linked || found != RUNTIME_ENTRY_OTHER || runtime_json_text(record, "digest") == NULL ||
         runtime_change_is_as_written(record, &out_of_memory))) {
        return 1;
    }
    int is_readable = !out_of_memory && can_be_read(path, &out_of_memory);
    if (out_of_memory) {
        *reversal = reversal_out_of_memory(note);
    } else if (is_readable) {
        write_note(note, "you changed this file since the host wrote it, so it was left: %s", path);
        *reversal = RUNTIME_CHANGE_DRIFTED;
    } else {
        write_note(note, "it cannot be read, so nobody can tell whether you changed it: %s", path);
        *reversal = RUNTIME_CHANGE_NOT_REVERSED;
    }
    return 0;
}

int runtime_change_is_lock_file(const cJSON *change) {
    return is_kind(change, "file") && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, RUNTIME_CHANGE_IS_LOCK));
}

static runtime_change_reversal lock_file_is_link(const char *path, runtime_change_note *note) {
    write_note(note, "a link now stands where the host created a lock file; it was left: %s", path);
    return RUNTIME_CHANGE_DRIFTED;
}

static runtime_change_reversal lock_file_is_folder(const char *path, runtime_change_note *note) {
    write_note(note, "a directory now stands where the host created a file; it was left: %s", path);
    return RUNTIME_CHANGE_DRIFTED;
}

static runtime_change_reversal remove_lock_file(const char *path, runtime_change_note *note) {
    spisor_prepared_path prepared;
    spisor_status status = spisor_prepare_path(path, &prepared);
    if (status == SPISOR_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    spisor_lock_removal removal = status == SPISOR_OK ? runtime_remove_lock_file(&prepared) : SPISOR_LOCK_NOT_REMOVED;
    if (status == SPISOR_OK) {
        spisor_release_prepared_path(&prepared);
    }
    if (removal == SPISOR_LOCK_IS_LINK) {
        return lock_file_is_link(path, note);
    }
    if (removal == SPISOR_LOCK_NOT_EMPTY) {
        write_note(note, "you changed this file since the host wrote it, so it was left: %s", path);
        return RUNTIME_CHANGE_DRIFTED;
    }
    if (removal != SPISOR_LOCK_REMOVED) {
        write_note(note, removal == SPISOR_LOCK_HELD ? "another program still holds the lock %s"
                                                     : "the lock file the host created could not be deleted: %s", path);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    return RUNTIME_CHANGE_REVERSED;
}

/** @implNote Whoever follows a link locks the file behind it, so a link that is gone would let two hold the lock. */
static runtime_change_reversal reverse_lock_file(const char *path, runtime_change_note *note) {
    int out_of_memory = 0;
    int is_linked = spisor_is_link(path, &out_of_memory);
    runtime_entry_kind found = runtime_probe_entry(path);
    if (out_of_memory || found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (is_linked) {
        return lock_file_is_link(path, note);
    }
    return found == RUNTIME_ENTRY_MISSING     ? RUNTIME_CHANGE_REVERSED
           : found == RUNTIME_ENTRY_DIRECTORY ? lock_file_is_folder(path, note)
                                              : remove_lock_file(path, note);
}

/** @implNote A file the user changed is their text by then, so removing the host leaves it and says so. */
static runtime_change_reversal reverse_file(const cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "path");
    runtime_change_reversal reversal = RUNTIME_CHANGE_REVERSED;
    if (runtime_change_is_lock_file(record)) {
        return reverse_lock_file(path, note);
    }
    if (!is_deletable(record, &reversal, note)) {
        return reversal;
    }
    runtime_entry_outcome removed = runtime_remove_file_entry(path);
    if (removed == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (removed == RUNTIME_ENTRY_KEPT) {
        write_note(note, "a directory now stands where the host created a file; it was left: %s", path);
        return RUNTIME_CHANGE_DRIFTED;
    }
    if (removed != RUNTIME_ENTRY_DONE) {
        write_note(note, "the file the host created could not be deleted: %s", path);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    int still_running = spisor_remove_set_aside(path);
    if (still_running < 0) {
        return reversal_out_of_memory(note);
    }
    if (still_running > 0) {
        write_note(note, "an earlier copy of %s still runs and was left beside it", path);
    }
    return RUNTIME_CHANGE_REVERSED;
}

static runtime_change_step prepare_moved_file(const cJSON *change, cJSON **record, runtime_change_note *note) {
    static const char *const members[] = {"path", "aside", "stays"};
    const char *path = runtime_json_text(change, "path");
    const char *aside = runtime_json_text(change, "aside");
    runtime_entry_kind found = runtime_probe_entry(path);
    runtime_entry_kind kept = runtime_probe_entry(aside);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY || kept == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (found != RUNTIME_ENTRY_OTHER) {
        return refuse(note, "there is no file to move aside", path);
    }
    if (kept != RUNTIME_ENTRY_MISSING) {
        return refuse(note, "something already stands where the file would be kept; nothing was moved", aside);
    }
    int stays = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "stays"));
    *record = runtime_change_record_with(change, members, stays ? 3 : 2);
    return *record != NULL ? RUNTIME_CHANGE_DONE : runtime_change_out_of_memory(note);
}

static runtime_change_step perform_moved_file(const cJSON *change, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    spisor_status moved = runtime_move_file_over(path, runtime_json_text(change, "aside"));
    if (moved == SPISOR_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    return moved == SPISOR_OK ? RUNTIME_CHANGE_DONE : fail(note, "the file could not be moved aside", path);
}

/** @implNote A file put at path since is the user's newer one, so the old one stays aside and is named. */
static runtime_change_reversal reverse_moved_file(const cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "path");
    const char *aside = runtime_json_text(record, "aside");
    runtime_entry_kind kept = runtime_probe_entry(aside);
    runtime_entry_kind found = runtime_probe_entry(path);
    if (kept == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY || found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (kept == RUNTIME_ENTRY_MISSING) {
        return RUNTIME_CHANGE_REVERSED;
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "stays"))) {
        write_note(note, "a file written there after the first one was moved aside is kept: %s", aside);
        return RUNTIME_CHANGE_DRIFTED;
    }
    if (found != RUNTIME_ENTRY_MISSING) {
        write_note(note, "another file now stands where one was moved aside; the old one was left: %s", aside);
        return RUNTIME_CHANGE_DRIFTED;
    }
    spisor_status moved = runtime_move_file_over(aside, path);
    if (moved == SPISOR_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (moved != SPISOR_OK) {
        write_note(note, "the file moved aside could not be put back: %s", aside);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    return RUNTIME_CHANGE_REVERSED;
}

/**
 * What stands at path for a host that wants a folder there: DIRECTORY for a real one, and *is_linked set where it is a
 * link that leads to one.
 *
 * @implNote That link is the user's way to their folder, which every program follows, so it is never recorded: an undo
 * would else have to take away a link nobody here made.
 */
static runtime_entry_kind probe_folder(const char *path, int *is_linked) {
    runtime_entry_kind itself = runtime_probe_entry(path);
    runtime_entry_kind followed = itself == RUNTIME_ENTRY_OTHER ? runtime_probe_followed(path) : itself;
    *is_linked = itself == RUNTIME_ENTRY_OTHER && followed == RUNTIME_ENTRY_DIRECTORY;
    return *is_linked || followed == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? followed : itself;
}

static runtime_change_step prepare_directory(const cJSON *change, const cJSON *holder, cJSON **record,
                                             runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    int is_linked = 0;
    runtime_entry_kind found = probe_folder(path, &is_linked);
    if (found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (found == RUNTIME_ENTRY_OTHER || found == RUNTIME_ENTRY_UNKNOWN) {
        return refuse(note, "something that is not a directory already exists there; it was left unchanged", path);
    }
    if (is_linked || (found == RUNTIME_ENTRY_DIRECTORY && holder == NULL)) {
        return RUNTIME_CHANGE_UNNEEDED;
    }
    static const char *const members[] = {"path"};
    *record = runtime_change_record_with(change, members, 1);
    return *record != NULL ? RUNTIME_CHANGE_DONE : runtime_change_out_of_memory(note);
}

static runtime_change_step perform_directory(const cJSON *change, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "path");
    runtime_entry_outcome created = runtime_create_directory(path);
    if (created == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    if (created != RUNTIME_ENTRY_DONE) {
        return fail(note, "the directory could not be created (does its parent exist?)", path);
    }
    return RUNTIME_CHANGE_DONE;
}

static runtime_change_reversal reverse_directory(const cJSON *record, int held, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "path");
    runtime_entry_outcome removed = held ? RUNTIME_ENTRY_DONE : runtime_remove_empty_directory(path);
    if (removed == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (removed == RUNTIME_ENTRY_KEPT) {
        write_note(note, "the directory the host created holds something it did not create, or is no longer a "
                         "directory; it was left: %s", path);
        return RUNTIME_CHANGE_DRIFTED;
    }
    if (removed != RUNTIME_ENTRY_DONE) {
        write_note(note, "the directory the host created could not be removed: %s", path);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    return RUNTIME_CHANGE_REVERSED;
}

static int read_text(const char *path, text_buffer *text) {
    spisor_read_outcome outcome;
    text->bytes = (char *)spisor_read_file_reporting(path, &text->length, &outcome);
    text->out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return text->bytes != NULL;
}

static line_span find_last_line(const text_buffer *text, const char *line) {
    line_span span = {0, 0, 0};
    size_t line_length = strlen(line);
    size_t start = 0;
    while (start < text->length) {
        const char *newline = memchr(text->bytes + start, '\n', text->length - start);
        size_t line_end = newline == NULL ? text->length : (size_t)(newline - text->bytes);
        size_t content_end = line_end > start && text->bytes[line_end - 1] == '\r' ? line_end - 1 : line_end;
        if (content_end - start == line_length && memcmp(text->bytes + start, line, line_length) == 0) {
            span.start = start;
            span.end = newline == NULL ? text->length : line_end + 1;
            span.found = 1;
        }
        start = line_end + 1;
    }
    return span;
}

/** Whether the file at path can be read as text; 0 with *out_of_memory set when memory ran out. */
static int source_is_readable(const char *path, int *out_of_memory) {
    text_buffer text;
    int is_readable = read_text(path, &text);
    spisor_memory_release(text.bytes);
    *out_of_memory = text.out_of_memory;
    return is_readable;
}

static runtime_change_presence line_presence(const char *path, const char *line) {
    text_buffer text;
    int found = read_text(path, &text) && find_last_line(&text, line).found;
    spisor_memory_release(text.bytes);
    if (text.out_of_memory) {
        return RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY;
    }
    return found ? RUNTIME_CHANGE_PRESENT : RUNTIME_CHANGE_ABSENT;
}

static int is_unterminated(const text_buffer *text) {
    return text->length > 0 && text->bytes[text->length - 1] != '\n';
}

static int add_separated(cJSON *record, int separated) {
    cJSON *existing = cJSON_GetObjectItemCaseSensitive(record, "separated");
    if (existing != NULL) {
        cJSON_SetBoolValue(existing, separated);
        return 1;
    }
    return cJSON_AddBoolToObject(record, "separated", separated) != NULL;
}

static int is_holder_flag(const cJSON *holder, const char *member) {
    return holder != NULL && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(holder, member));
}

static int may_create(const cJSON *change, const char *path) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(change, "create")) &&
           runtime_probe_entry(path) == RUNTIME_ENTRY_MISSING;
}

static runtime_change_step record_profile_line(const cJSON *change, int separated, int created, cJSON **record,
                                               runtime_change_note *note) {
    static const char *const members[] = {"file", "line"};
    *record = runtime_change_record_with(change, members, 2);
    if (*record != NULL && (!add_separated(*record, separated) ||
                            (created && cJSON_AddTrueToObject(*record, "created") == NULL))) {
        cJSON_Delete(*record);
        *record = NULL;
    }
    return *record != NULL ? RUNTIME_CHANGE_DONE : runtime_change_out_of_memory(note);
}

/**
 * @implNote A record of a line another host already holds inherits that host's separated and created,
 * so whichever record is reversed last undoes exactly what the first one did, the file it created
 * included.
 */
static runtime_change_step prepare_profile_line(const cJSON *change, const cJSON *holder, cJSON **record,
                                                runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    text_buffer text;
    if (!read_text(path, &text) && text.out_of_memory) {
        return runtime_change_out_of_memory(note);
    }
    if (text.bytes == NULL) {
        return may_create(change, path) ? record_profile_line(change, 0, 1, record, note)
                                        : refuse(note, "the profile file does not exist or cannot be read", path);
    }
    int present = find_last_line(&text, runtime_json_text(change, "line")).found;
    int separated = present ? is_holder_flag(holder, "separated") : is_unterminated(&text);
    spisor_memory_release(text.bytes);
    if (present && holder == NULL) {
        return RUNTIME_CHANGE_UNNEEDED;
    }
    return record_profile_line(change, separated, present && is_holder_flag(holder, "created"), record, note);
}

/**
 * @implNote CRLF only when every line ending in the file is CRLF: one stray CRLF in a LF profile would
 * otherwise give the appended PATH line a carriage return, which POSIX shells keep in the last entry.
 */
static int is_every_line_crlf(const text_buffer *text) {
    size_t endings = 0;
    for (size_t index = 0; index < text->length; index++) {
        if (text->bytes[index] != '\n') {
            continue;
        }
        if (index == 0 || text->bytes[index - 1] != '\r') {
            return 0;
        }
        endings++;
    }
    return endings > 0;
}

static const char *line_ending_of(const text_buffer *text) {
    return is_every_line_crlf(text) ? "\r\n" : "\n";
}

static spisor_status append_line(const char *path, const text_buffer *text, const char *line, int separated) {
    const char *ending = line_ending_of(text);
    size_t size = text->length + 2 * strlen(ending) + strlen(line) + 1;
    char *bytes = spisor_memory_allocate(size);
    if (bytes == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    memcpy(bytes, text->bytes, text->length);
    int appended = snprintf(bytes + text->length, size - text->length, "%s%s%s", separated ? ending : "", line, ending);
    spisor_status written = appended > 0 ? spisor_replace_file(path, (const uint8_t *)bytes,
                                                                text->length + (size_t)appended)
                                         : SPISOR_REFUSED;
    spisor_memory_release(bytes);
    return written;
}

static runtime_change_step create_profile(const char *path, const char *line, runtime_change_note *note) {
    size_t size = strlen(line) + 2;
    char *bytes = spisor_memory_allocate(size);
    if (bytes == NULL) {
        return runtime_change_out_of_memory(note);
    }
    snprintf(bytes, size, "%s\n", line);
    runtime_entry_outcome created = runtime_create_new_file(path, (const uint8_t *)bytes, size - 1, 0);
    spisor_memory_release(bytes);
    if (created == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    return created == RUNTIME_ENTRY_DONE ? RUNTIME_CHANGE_DONE : fail(note, "the profile could not be created", path);
}

static runtime_change_step perform_profile_line(const cJSON *change, cJSON *record, runtime_change_note *note) {
    const char *path = runtime_json_text(change, "file");
    const char *line = runtime_json_text(change, "line");
    text_buffer text;
    if (!read_text(path, &text) && text.out_of_memory) {
        return runtime_change_out_of_memory(note);
    }
    if (text.bytes == NULL && is_holder_flag(record, "created")) {
        return create_profile(path, line, note);
    }
    if (text.bytes == NULL) {
        return fail(note, "the profile file could not be read", path);
    }
    spisor_status written = SPISOR_OK;
    if (!find_last_line(&text, line).found) {
        int separated = is_unterminated(&text);
        written = add_separated(record, separated) ? append_line(path, &text, line, separated) : SPISOR_OUT_OF_MEMORY;
    }
    spisor_memory_release(text.bytes);
    if (written == SPISOR_OUT_OF_MEMORY) {
        return runtime_change_out_of_memory(note);
    }
    return written == SPISOR_OK ? RUNTIME_CHANGE_DONE : fail(note, "the line could not be added", path);
}

static size_t trailing_newline_length(const char *bytes, size_t length) {
    if (length >= 2 && bytes[length - 2] == '\r' && bytes[length - 1] == '\n') {
        return 2;
    }
    return length >= 1 && bytes[length - 1] == '\n' ? 1 : 0;
}

static int remove_line(const char *path, const text_buffer *text, line_span span, int separated) {
    size_t kept = text->length - (span.end - span.start);
    char *bytes = spisor_memory_allocate(kept + 1);
    if (bytes == NULL) {
        return 0;
    }
    memcpy(bytes, text->bytes, span.start);
    memcpy(bytes + span.start, text->bytes + span.end, text->length - span.end);
    if (separated && span.end == text->length) {
        kept -= trailing_newline_length(bytes, kept);
    }
    int written = spisor_replace_file(path, (const uint8_t *)bytes, kept) == SPISOR_OK;
    spisor_memory_release(bytes);
    return written;
}

static int is_empty_file(const char *path, int *out_of_memory) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    spisor_memory_release(bytes);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    return bytes != NULL && length == 0;
}

/** Deletes a profile the host created once the line is all it held; anything the user added keeps it. */
static runtime_entry_outcome remove_emptied_profile(const cJSON *record, const char *path) {
    int out_of_memory = 0;
    if (!is_holder_flag(record, "created") || !is_empty_file(path, &out_of_memory)) {
        return out_of_memory ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_DONE;
    }
    int is_linked = spisor_is_link(path, &out_of_memory);
    if (is_linked || out_of_memory) {
        return out_of_memory ? RUNTIME_ENTRY_OUT_OF_MEMORY : RUNTIME_ENTRY_DONE;
    }
    return runtime_remove_file_entry(path);
}

static runtime_change_reversal reverse_profile_line(const cJSON *record, int held, runtime_change_note *note) {
    const char *path = runtime_json_text(record, "file");
    text_buffer text;
    if (held) {
        return RUNTIME_CHANGE_REVERSED;
    }
    if (!read_text(path, &text)) {
        return text.out_of_memory ? reversal_out_of_memory(note) : RUNTIME_CHANGE_REVERSED;
    }
    line_span span = find_last_line(&text, runtime_json_text(record, "line"));
    int removed = !span.found ||
                  remove_line(path, &text, span, cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "separated")));
    spisor_memory_release(text.bytes);
    if (!removed) {
        write_note(note, "the line could not be removed from %s", path);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    runtime_entry_outcome emptied = remove_emptied_profile(record, path);
    if (emptied == RUNTIME_ENTRY_OUT_OF_MEMORY) {
        return reversal_out_of_memory(note);
    }
    if (emptied != RUNTIME_ENTRY_DONE) {
        write_note(note, "the profile the host created could not be deleted: %s", path);
        return RUNTIME_CHANGE_NOT_REVERSED;
    }
    return RUNTIME_CHANGE_REVERSED;
}

runtime_change_step runtime_change_children(const cJSON *change, cJSON **children, runtime_change_note *note) {
    *children = NULL;
    return is_kind(change, "path-entry") ? runtime_path_entry_children(change, children, note) : RUNTIME_CHANGE_DONE;
}

runtime_change_step runtime_change_prepare(const cJSON *change, const cJSON *holder, cJSON **record,
                                           runtime_change_note *note) {
    *record = NULL;
    if (is_kind(change, "file")) {
        return prepare_file(change, record, note);
    }
    if (is_kind(change, "moved-file")) {
        return prepare_moved_file(change, record, note);
    }
    if (is_kind(change, "directory")) {
        return prepare_directory(change, holder, record, note);
    }
    if (is_kind(change, "json-key")) {
        return runtime_json_key_prepare(change, record, note);
    }
    if (is_kind(change, "path-entry")) {
        return runtime_path_entry_prepare(change, holder, record, note);
    }
    return prepare_profile_line(change, holder, record, note);
}

runtime_change_step runtime_change_perform(const cJSON *change, cJSON *record, runtime_change_note *note) {
    if (is_kind(change, "file")) {
        return perform_file(change, note);
    }
    if (is_kind(change, "moved-file")) {
        return perform_moved_file(change, note);
    }
    if (is_kind(change, "directory")) {
        return perform_directory(change, note);
    }
    if (is_kind(change, "json-key")) {
        return runtime_json_key_perform(change, record, note);
    }
    if (is_kind(change, "path-entry")) {
        return runtime_path_entry_perform(change, record, note);
    }
    return perform_profile_line(change, record, note);
}

static runtime_change_presence presence_of(int on_disk) {
    return on_disk ? RUNTIME_CHANGE_PRESENT : RUNTIME_CHANGE_ABSENT;
}

static runtime_change_presence presence_as(const cJSON *record, const char *member, runtime_entry_kind wanted) {
    runtime_entry_kind found = runtime_probe_entry(runtime_json_text(record, member));
    return found == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY ? RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY
                                                       : presence_of(found == wanted);
}

runtime_change_presence runtime_change_is_on_disk(const cJSON *record) {
    if (is_kind(record, "file")) {
        return presence_as(record, "path", RUNTIME_ENTRY_OTHER);
    }
    if (is_kind(record, "moved-file")) {
        return presence_as(record, "aside", RUNTIME_ENTRY_OTHER);
    }
    if (is_kind(record, "directory")) {
        return presence_as(record, "path", RUNTIME_ENTRY_DIRECTORY);
    }
    if (is_kind(record, "json-key")) {
        return runtime_json_key_is_on_disk(record);
    }
    if (is_kind(record, "path-entry")) {
        return runtime_path_entry_is_on_disk(record);
    }
    if (!is_kind(record, "profile-line")) {
        return RUNTIME_CHANGE_ABSENT;
    }
    return line_presence(runtime_json_text(record, "file"), runtime_json_text(record, "line"));
}

runtime_change_step runtime_change_set_again(const cJSON *record, runtime_change_note *note) {
    return runtime_json_key_set_again(record, note);
}

int runtime_change_is_taken_out(const cJSON *record, int *out_of_memory) {
    *out_of_memory = 0;
    if (is_kind(record, "json-key")) {
        return runtime_json_key_is_taken_out(record, out_of_memory);
    }
    const char *path = runtime_json_text(record, "file");
    if (!is_kind(record, "profile-line") || !source_is_readable(path, out_of_memory)) {
        return 0;
    }
    runtime_change_presence presence = line_presence(path, runtime_json_text(record, "line"));
    *out_of_memory = presence == RUNTIME_CHANGE_PRESENCE_OUT_OF_MEMORY;
    return presence == RUNTIME_CHANGE_ABSENT;
}

runtime_change_reversal runtime_change_reverse(const cJSON *record, int held, runtime_change_note *note) {
    note->detail[0] = '\0';
    if (is_kind(record, "file")) {
        return reverse_file(record, note);
    }
    if (is_kind(record, "moved-file")) {
        return reverse_moved_file(record, note);
    }
    if (is_kind(record, "directory")) {
        return reverse_directory(record, held, note);
    }
    if (is_kind(record, "json-key")) {
        return runtime_json_key_reverse(record, note);
    }
    if (is_kind(record, "profile-line")) {
        return reverse_profile_line(record, held, note);
    }
    if (is_kind(record, "path-entry")) {
        return runtime_path_entry_reverse(record, held, note);
    }
    write_note(note, "the record's kind is not one this runtime can reverse");
    return RUNTIME_CHANGE_NOT_REVERSED;
}
