#include "secret_file.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "spisor/file.h"
#include "spisor/json_file.h"
#include "spisor/json_write.h"
#include "kept_format.h"
#include "path_separator.h"
#include "text_copy.h"

typedef int (*entry_matcher)(const char *entry, const char *pattern);

cJSON *runtime_read_secret_file(const char *path, runtime_secret_file_answer *answer) {
    spisor_json_file_state state;
    cJSON *entries = spisor_read_json_file(path, &state);
    if (state == SPISOR_JSON_FILE_ABSENT) {
        entries = cJSON_CreateObject();
        *answer = entries != NULL ? RUNTIME_SECRET_FILE_DONE : RUNTIME_SECRET_FILE_OUT_OF_MEMORY;
        return entries;
    }
    if (state == SPISOR_JSON_FILE_PARSED && cJSON_IsObject(entries) && !runtime_is_known_format(entries)) {
        cJSON_Delete(entries);
        *answer = RUNTIME_SECRET_FILE_OTHER_FORMAT;
        return NULL;
    }
    if (state == SPISOR_JSON_FILE_PARSED && cJSON_IsObject(entries)) {
        *answer = RUNTIME_SECRET_FILE_DONE;
        return entries;
    }
    cJSON_Delete(entries);
    *answer = state == SPISOR_JSON_FILE_OUT_OF_MEMORY ? RUNTIME_SECRET_FILE_OUT_OF_MEMORY : RUNTIME_SECRET_FILE_UNREADABLE;
    return NULL;
}

/** The directory part of path, freed; an empty string when path names a file at a root. */
static char *directory_of(const char *path) {
    size_t length = strlen(path);
    while (length > 0 && !spisor_is_any_separator(path[length - 1])) {
        length--;
    }
    size_t directory_length = length > 0 ? length - 1 : 0;
    char *directory = spisor_memory_allocate(directory_length + 1);
    if (directory != NULL) {
        memcpy(directory, path, directory_length);
        directory[directory_length] = '\0';
    }
    return directory;
}

static spisor_status make_parent_directory(const char *path) {
    char *directory = directory_of(path);
    spisor_status made = directory == NULL      ? SPISOR_OUT_OF_MEMORY
                         : directory[0] == '\0' ? SPISOR_OK
                                                : spisor_make_directories(directory);
    spisor_memory_release(directory);
    return made;
}

spisor_status runtime_lock_secret_file(const char *path, const runtime_lock_wait *wait, spisor_lock **guard,
                                         cJSON **held) {
    size_t length = strlen(path);
    char *lock_path;
    spisor_status status = make_parent_directory(path);
    *guard = NULL;
    if (status != SPISOR_OK) {
        return status;
    }
    lock_path = spisor_memory_allocate(length + sizeof ".lock");
    if (lock_path == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    memcpy(lock_path, path, length);
    memcpy(lock_path + length, ".lock", sizeof ".lock");
    status = runtime_take_lock(lock_path, wait, guard);
    if (status == SPISOR_NONE) {
        *held = runtime_held_lock_refusal(lock_path, "the secrets file");
    }
    spisor_memory_release(lock_path);
    return status;
}

static char *file_text(const cJSON *entries, size_t *length) {
    char *text = spisor_json_stringify_pretty(entries);
    if (text == NULL) {
        return NULL;
    }
    *length = strlen(text);
    char *terminated = spisor_memory_reallocate(text, *length + 2);
    if (terminated == NULL) {
        spisor_memory_release(text);
        return NULL;
    }
    terminated[(*length)++] = '\n';
    terminated[*length] = '\0';
    return terminated;
}

runtime_secret_file_answer runtime_write_secret_file(const char *path, const cJSON *entries) {
    size_t length;
    char *text = file_text(entries, &length);
    if (text == NULL) {
        return RUNTIME_SECRET_FILE_OUT_OF_MEMORY;
    }
    spisor_status written = make_parent_directory(path);
    if (written == SPISOR_OK) {
        written = spisor_replace_private_file(path, (const uint8_t *)text, length);
    }
    spisor_memory_release(text);
    if (written != SPISOR_REFUSED) {
        return written == SPISOR_OK ? RUNTIME_SECRET_FILE_DONE : RUNTIME_SECRET_FILE_OUT_OF_MEMORY;
    }
    int out_of_memory;
    int linked = spisor_is_link(path, &out_of_memory);
    return out_of_memory ? RUNTIME_SECRET_FILE_OUT_OF_MEMORY
           : linked      ? RUNTIME_SECRET_FILE_LINKED
                         : RUNTIME_SECRET_FILE_UNWRITABLE;
}

char *runtime_get_file_secret(const char *path, const char *entry, runtime_secret_file_answer *answer) {
    cJSON *entries = runtime_read_secret_file(path, answer);
    const char *held = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entries, entry));
    char *value = held != NULL ? spisor_copy_text(held) : NULL;
    if (held != NULL && value == NULL) {
        *answer = RUNTIME_SECRET_FILE_OUT_OF_MEMORY;
    }
    cJSON_Delete(entries);
    return value;
}

static int replace_entry(cJSON *entries, const char *entry, const char *value) {
    cJSON *item = cJSON_CreateString(value);
    if (item == NULL) {
        return 0;
    }
    int placed = cJSON_GetObjectItemCaseSensitive(entries, entry) != NULL
                     ? cJSON_ReplaceItemInObjectCaseSensitive(entries, entry, item)
                     : cJSON_AddItemToObject(entries, entry, item);
    if (!placed) {
        cJSON_Delete(item);
    }
    return placed;
}

runtime_secret_file_answer runtime_put_file_secret(const char *path, const char *entry, const char *value) {
    runtime_secret_file_answer answer;
    cJSON *entries = runtime_read_secret_file(path, &answer);
    if (entries == NULL) {
        return answer;
    }
    answer = replace_entry(entries, entry, value) ? runtime_write_secret_file(path, entries)
                                                  : RUNTIME_SECRET_FILE_OUT_OF_MEMORY;
    cJSON_Delete(entries);
    return answer;
}

static int is_entry(const char *entry, const char *pattern) {
    return strcmp(entry, pattern) == 0;
}

static int is_under(const char *entry, const char *prefix) {
    return strncmp(entry, prefix, strlen(prefix)) == 0;
}

static int remove_matching(cJSON *entries, entry_matcher matches, const char *pattern) {
    int removed = 0;
    cJSON *item = entries->child;
    while (item != NULL) {
        cJSON *next = item->next;
        if (matches(item->string, pattern)) {
            cJSON_Delete(cJSON_DetachItemViaPointer(entries, item));
            removed++;
        }
        item = next;
    }
    return removed;
}

static runtime_secret_file_answer remove_from_file(const char *path, entry_matcher matches, const char *pattern) {
    runtime_secret_file_answer answer;
    cJSON *entries = runtime_read_secret_file(path, &answer);
    if (entries == NULL) {
        return answer;
    }
    if (remove_matching(entries, matches, pattern) > 0) {
        answer = runtime_write_secret_file(path, entries);
    }
    cJSON_Delete(entries);
    return answer;
}

runtime_secret_file_answer runtime_remove_file_secret(const char *path, const char *entry) {
    return remove_from_file(path, is_entry, entry);
}

runtime_secret_file_answer runtime_remove_file_secrets_under(const char *path, const char *prefix) {
    return remove_from_file(path, is_under, prefix);
}
