#ifndef SPISOR_TEST_LINKS_H
#define SPISOR_TEST_LINKS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define LINK_PRIVILEGE_MISSING 2
#define SKIPPED_EXIT_CODE 77

#if defined(_WIN32)
static inline int is_privilege_refusal(DWORD error) {
    return error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_INVALID_PARAMETER;
}

/** A link to target_path, a folder's when `folder` is 1, which Windows marks on the link itself. */
static inline int create_link_of(const char *link_path, const char *target_path, int folder) {
    wchar_t wide_link[1024];
    wchar_t wide_target[1024];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, link_path, -1, wide_link, 1024) == 0
        || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, target_path, -1, wide_target, 1024) == 0) {
        return 0;
    }
    for (wchar_t *cursor = wide_target; *cursor != 0; cursor++) {
        *cursor = *cursor == L'/' ? L'\\' : *cursor;
    }
    DeleteFileW(wide_link);
    DWORD flags = SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE | (folder ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0);
    if (CreateSymbolicLinkW(wide_link, wide_target, flags) != 0) {
        return 1;
    }
    return is_privilege_refusal(GetLastError()) ? LINK_PRIVILEGE_MISSING : 0;
}

static inline int is_link(const char *path) {
    wchar_t wide_path[1024];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide_path, 1024) == 0) {
        return 0;
    }
    DWORD attributes = GetFileAttributesW(wide_path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}
#else
static inline int create_link_of(const char *link_path, const char *target_path, int folder) {
    (void)folder;
    remove(link_path);
    return symlink(target_path, link_path) == 0;
}

static inline int is_link(const char *path) {
    struct stat status;
    return lstat(path, &status) == 0 && S_ISLNK(status.st_mode);
}
#endif

static inline int create_link(const char *link_path, const char *target_path) {
    return create_link_of(link_path, target_path, 0);
}

/** Has link lead to folder: a junction on Windows, which any user may make, elsewhere a symbolic link. */
static inline void link_folder(const char *folder, const char *link) {
    char command[3000];
#if defined(_WIN32)
    snprintf(command, sizeof command, "mklink /J \"%s\" \"%s\" >NUL", link, folder);
    for (char *at = strchr(command, '"'); *at != '\0'; at++) {
        *at = *at == '/' ? '\\' : *at;
    }
#else
    snprintf(command, sizeof command, "ln -s '%s' '%s'", folder, link);
#endif
    CHECK(system(command) == 0);
}

/** Removes a link to a folder and nothing it leads to; 0 when none stood there. */
static inline int remove_folder_link(const char *link) {
#if defined(_WIN32)
    return is_link(link) && RemoveDirectoryA(link) != 0;
#else
    return is_link(link) && unlink(link) == 0;
#endif
}

static int links_skipped = 0;

/**
 * Creates the link, or on a machine that refuses links without privilege records a skip and answers 0.
 *
 * @implNote CI must never skip, so there a refusal is a failure: a dotfiles symlink is a case every
 * runner has to prove.
 */
static inline int create_link_of_or_skip(const char *link_path, const char *target_path, int folder) {
    int created = create_link_of(link_path, target_path, folder);
    if (created == LINK_PRIVILEGE_MISSING && getenv("CI") == NULL) {
        links_skipped = 1;
        printf("SKIP symlink tests: this platform refuses to create symlinks without privilege\n");
        return 0;
    }
    CHECK(created == 1);
    return created == 1;
}

static inline int create_link_or_skip(const char *link_path, const char *target_path) {
    return create_link_of_or_skip(link_path, target_path, 0);
}

/** create_link_or_skip for a link to a folder. */
static inline int create_folder_link_or_skip(const char *link_path, const char *target_path) {
    return create_link_of_or_skip(link_path, target_path, 1);
}

/** The exit code of a suite: a skip only when every check that ran passed and a link was refused. */
static inline int summary_with_links(const char *suite) {
    int failed = check_summary(suite);
    return failed == 0 && links_skipped ? SKIPPED_EXIT_CODE : failed;
}

#endif
