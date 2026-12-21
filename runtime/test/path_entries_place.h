#ifndef RUNTIME_TEST_PATH_ENTRIES_PLACE_H
#define RUNTIME_TEST_PATH_ENTRIES_PLACE_H

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

/**
 * The folder a test keeps its PATH entries in, in place of the user's PATH, as SPISOR_PATH_ENTRIES names it to a
 * command: `path-entries` below directory, made.
 *
 * @implNote A test build refuses a Windows path-entry that names no place, so a test that requests a command without
 * one fails rather than writing the PATH of whoever runs it.
 */
static inline void make_path_entries_place(const char *directory, char *place, size_t size) {
    snprintf(place, size, "%s/path-entries", directory);
    CHECK(spisor_make_directories(place) == SPISOR_OK);
}

static inline int path_entries_file_holds(const char *place, const char *file_name, const char *expected) {
    char file[1400];
    snprintf(file, sizeof file, "%s/%s", place, file_name);
    size_t length = 0;
    char *text = (char *)spisor_read_file_reporting(file, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    int found = text != NULL && strstr(text, expected) != NULL;
    spisor_memory_release(text);
    return found;
}

/** Whether the entries kept in place hold directory: on Windows in its Path file, elsewhere in a profile in it. */
static inline int path_entries_hold(const char *place, const char *directory) {
    char expected[1400];
#if defined(_WIN32)
    snprintf(expected, sizeof expected, "%s", directory);
    for (char *cursor = expected; *cursor != '\0'; cursor++) {
        *cursor = *cursor == '/' ? '\\' : *cursor;
    }
    return path_entries_file_holds(place, "Path", expected);
#else
    static const char *const profiles[] = {".profile", ".bashrc", ".zshrc", ".zprofile"};
    snprintf(expected, sizeof expected, "export PATH=\"%s:$PATH\"", directory);
    int found = 0;
    for (size_t index = 0; index < sizeof profiles / sizeof profiles[0] && !found; index++) {
        found = path_entries_file_holds(place, profiles[index], expected);
    }
    return found;
#endif
}

#endif
