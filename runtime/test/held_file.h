#ifndef RUNTIME_TEST_HELD_FILE_H
#define RUNTIME_TEST_HELD_FILE_H

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "spisor/allocation.h"

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/** A file the system refuses to delete until let_go. */
typedef struct held_file {
#if defined(_WIN32)
    HANDLE handle;
#else
    char folder[2048];
#endif
} held_file;

/** Whether the file at path is held; a user who may delete anything, root on POSIX, holds none. */
static inline int hold_file(held_file *held, const char *path) {
#if defined(_WIN32)
    wchar_t *wide = spisor_wide_path(path);
    held->handle = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return held->handle != INVALID_HANDLE_VALUE;
#else
    snprintf(held->folder, sizeof held->folder, "%s", path);
    *strrchr(held->folder, '/') = 0;
    return geteuid() != 0 && chmod(held->folder, 0500) == 0;
#endif
}

static inline void let_go(const held_file *held) {
#if defined(_WIN32)
    CloseHandle(held->handle);
#else
    CHECK(chmod(held->folder, 0700) == 0);
#endif
}

/** A file nobody can read until show_file. */
typedef struct hidden_file {
#if defined(_WIN32)
    HANDLE handle;
#else
    char path[2048];
#endif
} hidden_file;

static inline int hide_file(hidden_file *hidden, const char *path) {
#if defined(_WIN32)
    wchar_t *wide = spisor_wide_path(path);
    hidden->handle = CreateFileW(wide, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return hidden->handle != INVALID_HANDLE_VALUE;
#else
    snprintf(hidden->path, sizeof hidden->path, "%s", path);
    return geteuid() != 0 && chmod(path, 0) == 0;
#endif
}

static inline void show_file(const hidden_file *hidden) {
#if defined(_WIN32)
    CloseHandle(hidden->handle);
#else
    CHECK(chmod(hidden->path, 0600) == 0);
#endif
}

#endif
