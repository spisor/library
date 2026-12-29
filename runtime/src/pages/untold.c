#include "pages/untold.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "directory_listing.h"
#include "directory_tree.h"
#include "file_times.h"
#include "host_path.h"
#include "json_members.h"
#include "kept_format.h"
#include "node_json_file.h"
#include "random_value.h"
#include "registry.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "spisor/lock.h"
#include "terminal/pages.h"
#include "text_append.h"

#define EXTENSION ".json"
#define LOCK_NAME ".lock"

static uint32_t role_of(const cJSON *item) {
    const double role = cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(item, "role"));
    return role == TERMINAL_ROLE_SUCCESS_TEXT   ? TERMINAL_ROLE_SUCCESS_TEXT
           : role == TERMINAL_ROLE_WARNING_TEXT ? TERMINAL_ROLE_WARNING_TEXT
                                                : TERMINAL_ROLE_DANGER_TEXT;
}

static int gravity_of(uint32_t role) {
    return role == TERMINAL_ROLE_DANGER_TEXT ? 2 : role == TERMINAL_ROLE_WARNING_TEXT ? 1 : 0;
}

int runtime_pages_add_news(cJSON *news, char *text, uint32_t role) {
    cJSON *item = text == NULL ? NULL : cJSON_CreateObject();
    int is_added = item != NULL && runtime_json_add_text(item, "text", text) &&
                   cJSON_AddNumberToObject(item, "role", role) != NULL && cJSON_AddItemToArray(news, item);
    if (!is_added) {
        cJSON_Delete(item);
    }
    spisor_memory_release(text);
    return is_added;
}

char *runtime_pages_words_of_news(const cJSON *news, const char *said, uint32_t *role) {
    char *words = NULL;
    const cJSON *item;
    int is_first = said == NULL;
    int is_made = is_first || runtime_append_text(&words, "%s", said);
    cJSON_ArrayForEach(item, news) {
        const uint32_t own = role_of(item);
        is_made = is_made && runtime_append_text(&words, "%s%s", is_first ? "" : "\n", runtime_json_text(item, "text"));
        *role = is_first || gravity_of(own) > gravity_of(*role) ? own : *role;
        is_first = 0;
    }
    if (!is_made) {
        spisor_memory_release(words);
        return NULL;
    }
    return words;
}

static char *folder_of(const char *state, const char *host_id) {
    const char *segments[] = {state, "hosts", host_id, "untold"};
    return runtime_joined_segments(segments, 4);
}

/* Keeping. */

/** What of news is kept, as the file has it; NULL when memory runs out. */
static cJSON *file_of(const cJSON *news) {
    cJSON *file = cJSON_CreateObject();
    int is_made = file != NULL && cJSON_AddNumberToObject(file, "format", RUNTIME_KEPT_FORMAT) != NULL;
    cJSON *kept = is_made ? cJSON_AddArrayToObject(file, "news") : NULL;
    const cJSON *item;
    is_made = kept != NULL;
    cJSON_ArrayForEach(item, news) {
        if (is_made && role_of(item) != TERMINAL_ROLE_SUCCESS_TEXT) {
            cJSON *copy = cJSON_Duplicate(item, 1);
            is_made = copy != NULL && cJSON_AddItemToArray(kept, copy);
        }
    }
    if (!is_made) {
        cJSON_Delete(file);
        return NULL;
    }
    return file;
}

/** A path in folder no other closing has, later ones sorted behind earlier ones; NULL when memory runs out. */
static char *new_path(const char *folder, uint64_t drawn) {
    char name[64];
    snprintf(name, sizeof name, "%013.0f-%016" PRIx64 EXTENSION, floor(runtime_now_milliseconds()), drawn);
    return runtime_joined(folder, name);
}

static spisor_status write_new(const char *folder, const char *text) {
    uint64_t drawn = 0;
    if (!runtime_random_64(&drawn)) {
        return SPISOR_REFUSED;
    }
    spisor_status status = spisor_make_directories(folder);
    char *path = status == SPISOR_OK ? new_path(folder, drawn) : NULL;
    if (status == SPISOR_OK) {
        status = path == NULL ? SPISOR_OUT_OF_MEMORY : spisor_replace_file(path, (const uint8_t *)text, strlen(text));
    }
    spisor_memory_release(path);
    return status;
}

/** OK while host_id is registered, NONE once it was removed; OUT_OF_MEMORY. */
static spisor_status look_for_host(const char *state, const char *host_id) {
    cJSON *registration = NULL;
    const runtime_registry_answer answer = runtime_registry_load(state, host_id, &registration);
    cJSON_Delete(registration);
    return answer == RUNTIME_REGISTRY_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
           : answer == RUNTIME_REGISTRY_ABSENT      ? SPISOR_NONE
                                                    : SPISOR_OK;
}

spisor_status runtime_pages_keep_untold(const char *state, const char *host_id, const cJSON *news) {
    cJSON *file = file_of(news);
    if (file != NULL && cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(file, "news")) == 0) {
        cJSON_Delete(file);
        return SPISOR_OK;
    }
    const spisor_status host = file == NULL ? SPISOR_OUT_OF_MEMORY : look_for_host(state, host_id);
    if (host != SPISOR_OK) {
        cJSON_Delete(file);
        return host == SPISOR_NONE ? SPISOR_OK : host;
    }
    char *text = cJSON_PrintUnformatted(file);
    char *folder = text == NULL ? NULL : folder_of(state, host_id);
    spisor_status status = folder == NULL ? SPISOR_OUT_OF_MEMORY : write_new(folder, text);
    spisor_memory_release(folder);
    cJSON_free(text);
    cJSON_Delete(file);
    return status;
}

/* Taking. */

static int is_kept_file(const spisor_directory_entry *entry) {
    const size_t length = strlen(entry->name);
    const size_t extension = strlen(EXTENSION);
    return entry->is_file && length > extension && strcmp(entry->name + length - extension, EXTENSION) == 0;
}

/** Moves the items of kept that say something to the end of news, which needs no memory. */
static void move_news(cJSON *kept, cJSON *news) {
    while (cJSON_GetArraySize(kept) > 0) {
        cJSON *item = cJSON_DetachItemFromArray(kept, 0);
        if (runtime_json_nonempty_text(item, "text") == NULL || !cJSON_AddItemToArray(news, item)) {
            cJSON_Delete(item);
        }
    }
}

/** @implNote Its deletion is prepared first, so that memory running out never leaves it both taken and kept. */
static spisor_status take_file(const char *path, cJSON *news) {
    int out_of_memory = 0;
    cJSON *file = runtime_read_node_json(path, &out_of_memory);
    cJSON *kept = cJSON_GetObjectItemCaseSensitive(file, "news");
    if (out_of_memory || !runtime_is_known_format(file) || !cJSON_IsArray(kept)) {
        cJSON_Delete(file);
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    }
    runtime_file_removal *removal = runtime_prepare_file_removal(path);
    if (removal != NULL) {
        move_news(kept, news);
        runtime_carry_out_file_removal(removal);
    }
    cJSON_Delete(file);
    runtime_free_file_removal(removal);
    return removal == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

static spisor_status take_files(const char *folder, cJSON *news) {
    spisor_directory_listing listing;
    spisor_status status = spisor_list_directory(folder, &listing);
    for (size_t index = 0; index < listing.count && status == SPISOR_OK; index++) {
        if (is_kept_file(&listing.entries[index])) {
            char *path = runtime_joined(folder, listing.entries[index].name);
            status = path == NULL ? SPISOR_OUT_OF_MEMORY : take_file(path, news);
            spisor_memory_release(path);
        }
    }
    spisor_free_directory_listing(&listing);
    return status;
}

/** Whether folder holds a file to take, so that where none is no lock is made. */
static spisor_status look_for_files(const char *folder, int *has_files) {
    spisor_directory_listing listing;
    spisor_status status = spisor_list_directory(folder, &listing);
    *has_files = 0;
    for (size_t index = 0; index < listing.count; index++) {
        *has_files = *has_files || is_kept_file(&listing.entries[index]);
    }
    spisor_free_directory_listing(&listing);
    return status;
}

static spisor_status take_alone(const char *folder, cJSON *news) {
    char *path = runtime_joined(folder, LOCK_NAME);
    spisor_lock *lock = NULL;
    spisor_status status = path == NULL ? SPISOR_OUT_OF_MEMORY : spisor_try_lock_file(path, &lock);
    if (status == SPISOR_OK) {
        status = take_files(folder, news);
        spisor_unlock(lock);
    }
    spisor_memory_release(path);
    return status;
}

spisor_status runtime_pages_take_untold(const char *state, const char *host_id, cJSON *news) {
    char *folder = folder_of(state, host_id);
    int has_files = 0;
    spisor_status status = folder == NULL ? SPISOR_OUT_OF_MEMORY : look_for_files(folder, &has_files);
    if (status == SPISOR_OK && has_files) {
        status = take_alone(folder, news);
    }
    spisor_memory_release(folder);
    return status == SPISOR_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}
