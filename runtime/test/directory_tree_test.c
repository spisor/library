#include <string.h>

#include "check.h"
#include "directory_tree.h"
#include "file_replacement.h"
#include "scratch_directory.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

#if defined(_WIN32)
#include <windows.h>

#include "windows_file.h"
#endif

/** @file What an entry is said to be: missing, a folder or a file, and never missing while it is being replaced. */

#define PLACE RUNTIME_SCRATCH_PATH "/directory-tree"
#define ENTRY PLACE "/entry.json"

static void write_entry(const char *path) {
    CHECK(spisor_replace_file(path, (const uint8_t *)"{}", 2) == SPISOR_OK);
}

static void expect_kind(const char *path, runtime_entry_kind kind) {
    CHECK(runtime_probe_entry(path) == kind);
    CHECK(runtime_probe_followed(path) == kind);
    CHECK(runtime_is_real_file(path) == (kind == RUNTIME_ENTRY_OTHER));
}

static void an_entry_is_missing_a_folder_or_a_file(void) {
    start_empty_directory(PLACE);
    expect_kind(PLACE, RUNTIME_ENTRY_DIRECTORY);
    expect_kind(ENTRY, RUNTIME_ENTRY_MISSING);
    expect_kind(PLACE "/none/entry.json", RUNTIME_ENTRY_MISSING);
    write_entry(ENTRY);
    expect_kind(ENTRY, RUNTIME_ENTRY_OTHER);
}

#if defined(_WIN32)
static DWORD WINAPI finish_the_replacing_after_a_moment(LPVOID replacement) {
    int out_of_memory;
    Sleep(200);
    return (DWORD)spisor_windows_move_over(replacement, ENTRY, &out_of_memory);
}

/** Halts a replacing where Windows has taken the old file from the name and not yet given it the new one. */
static HANDLE halt_a_replacing(char *replacement) {
    start_empty_directory(PLACE);
    write_entry(replacement);
    HANDLE thread = CreateThread(NULL, 0, finish_the_replacing_after_a_moment, replacement, 0, NULL);
    CHECK(thread != NULL);
    return thread;
}

static void expect_replaced(HANDLE thread) {
    DWORD moved = 0;
    WaitForSingleObject(thread, 5000);
    CHECK(GetExitCodeThread(thread, &moved) && moved == 1);
    CloseHandle(thread);
}

static void a_file_being_replaced_is_not_missing(void) {
    char *replacement = spisor_temporary_path_for(ENTRY);
    HANDLE thread = halt_a_replacing(replacement);
    CHECK(runtime_probe_entry(ENTRY) == RUNTIME_ENTRY_OTHER);
    expect_replaced(thread);
    thread = halt_a_replacing(replacement);
    CHECK(runtime_probe_followed(ENTRY) == RUNTIME_ENTRY_OTHER);
    expect_replaced(thread);
    thread = halt_a_replacing(replacement);
    CHECK(runtime_is_real_file(ENTRY));
    expect_replaced(thread);
    spisor_memory_release(replacement);
}
#endif

int main(void) {
    an_entry_is_missing_a_folder_or_a_file();
#if defined(_WIN32)
    a_file_being_replaced_is_not_missing();
#endif
    return check_summary("directory_tree_test");
}
