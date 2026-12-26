#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "directory_listing.h"

#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "host_rules.h"
#include "memory_error.h"
#include "text_copy.h"

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#include "windows_attributes.h"
#else
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#endif

typedef struct entry_buffer {
    spisor_directory_entry *entries;
    size_t count;
    size_t capacity;
} entry_buffer;

static int is_dot_entry(const char *name) {
    return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

static int grow(entry_buffer *buffer) {
    if (buffer->count < buffer->capacity) {
        return 1;
    }
    size_t capacity = buffer->capacity == 0 ? 16 : buffer->capacity * 2;
    spisor_directory_entry *grown = spisor_memory_reallocate(buffer->entries, capacity * sizeof(*grown));
    if (grown == NULL) {
        return 0;
    }
    buffer->entries = grown;
    buffer->capacity = capacity;
    return 1;
}

static int append(entry_buffer *buffer, const char *name, int is_directory, int is_file) {
    if (!grow(buffer)) {
        return 0;
    }
    char *owned = spisor_copy_text(name);
    if (owned == NULL) {
        return 0;
    }
    buffer->entries[buffer->count].name = owned;
    buffer->entries[buffer->count].is_directory = is_directory;
    buffer->entries[buffer->count].is_file = is_file;
    buffer->count++;
    return 1;
}

static int compare_entries(const void *left, const void *right) {
    return strcmp(((const spisor_directory_entry *)left)->name, ((const spisor_directory_entry *)right)->name);
}

void spisor_free_directory_listing(spisor_directory_listing *listing) {
    for (size_t index = 0; index < listing->count; index++) {
        spisor_memory_release(listing->entries[index].name);
    }
    spisor_memory_release(listing->entries);
    listing->entries = NULL;
    listing->count = 0;
}

static spisor_status finish_listing(entry_buffer *buffer, spisor_status status, spisor_directory_listing *listing) {
    if (status != SPISOR_OK) {
        spisor_directory_listing partial = {buffer->entries, buffer->count};
        spisor_free_directory_listing(&partial);
        return status;
    }
    if (buffer->count > 1) {
        qsort(buffer->entries, buffer->count, sizeof(*buffer->entries), compare_entries);
    }
    listing->entries = buffer->entries;
    listing->count = buffer->count;
    return SPISOR_OK;
}

#if defined(_WIN32)

static char *to_utf8(const wchar_t *wide) {
    int length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (length <= 0) {
        return NULL;
    }
    char *narrow = spisor_memory_allocate((size_t)length);
    if (narrow != NULL && WideCharToMultiByte(CP_UTF8, 0, wide, -1, narrow, length, NULL, NULL) <= 0) {
        spisor_memory_release(narrow);
        return NULL;
    }
    return narrow;
}

static spisor_status read_found_entries(HANDLE handle, WIN32_FIND_DATAW *found, entry_buffer *buffer) {
    spisor_status status = SPISOR_OK;
    do {
        char *name = to_utf8(found->cFileName);
        DWORD attributes = found->dwFileAttributes;
        if (name == NULL ||
            (!is_dot_entry(name) && !append(buffer, name, spisor_is_real_directory(attributes), spisor_is_real_file(attributes)))) {
            status = SPISOR_OUT_OF_MEMORY;
        }
        spisor_memory_release(name);
    } while (status == SPISOR_OK && FindNextFileW(handle, found));
    return status == SPISOR_OK && GetLastError() != ERROR_NO_MORE_FILES ? SPISOR_REFUSED : status;
}

static spisor_status wide_pattern_of(const char *path, wchar_t **wide_pattern) {
    *wide_pattern = NULL;
    if (!spisor_is_convertible_path(path)) {
        return SPISOR_REFUSED;
    }
    char *pattern = spisor_joined_path(path, "*");
    *wide_pattern = pattern == NULL ? NULL : spisor_wide_path(pattern);
    spisor_memory_release(pattern);
    return *wide_pattern == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

spisor_status spisor_list_directory(const char *path, spisor_directory_listing *listing) {
    memset(listing, 0, sizeof(*listing));
    wchar_t *wide_pattern;
    spisor_status status = wide_pattern_of(path, &wide_pattern);
    if (status != SPISOR_OK) {
        return status;
    }
    entry_buffer buffer = {NULL, 0, 0};
    WIN32_FIND_DATAW found;
    HANDLE handle = FindFirstFileW(wide_pattern, &found);
    DWORD reason = handle == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    spisor_memory_release(wide_pattern);
    if (handle == INVALID_HANDLE_VALUE) {
        return spisor_is_memory_windows_error(reason)                                ? SPISOR_OUT_OF_MEMORY
               : reason == ERROR_FILE_NOT_FOUND || reason == ERROR_PATH_NOT_FOUND ? SPISOR_OK
                                                                                  : SPISOR_REFUSED;
    }
    status = read_found_entries(handle, &found, &buffer);
    FindClose(handle);
    return finish_listing(&buffer, status, listing);
}

#else

static int append_directory_entry(entry_buffer *buffer, const char *parent, const char *name) {
    char *full = spisor_joined_path(parent, name);
    struct stat status;
    int stood = full != NULL && lstat(full, &status) == 0;
    spisor_memory_release(full);
    return full != NULL && append(buffer, name, stood && S_ISDIR(status.st_mode), stood && S_ISREG(status.st_mode));
}

spisor_status spisor_list_directory(const char *path, spisor_directory_listing *listing) {
    memset(listing, 0, sizeof(*listing));
    DIR *handle = opendir(path);
    if (handle == NULL) {
        return spisor_is_memory_errno(errno)             ? SPISOR_OUT_OF_MEMORY
               : errno == ENOENT || errno == ENOTDIR ? SPISOR_OK
                                                     : SPISOR_REFUSED;
    }
    entry_buffer buffer = {NULL, 0, 0};
    int complete = 1;
    struct dirent *entry;
    while (complete && (entry = readdir(handle)) != NULL) {
        complete = is_dot_entry(entry->d_name) || append_directory_entry(&buffer, path, entry->d_name);
    }
    closedir(handle);
    return finish_listing(&buffer, complete ? SPISOR_OK : SPISOR_OUT_OF_MEMORY, listing);
}

#endif
