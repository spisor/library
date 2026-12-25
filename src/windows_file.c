#if defined(_WIN32)
#include "windows_file.h"

#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "allocation.h"
#include "memory_error.h"
#include "wide_path.h"

#define HELD_ATTEMPTS 40
#define HELD_PAUSE_MILLISECONDS 25

/** The handle as a C stream, which owns it; NULL with *out_of_memory set when memory ran out making it one. */
static FILE *stream_of(HANDLE handle, int writing, int *out_of_memory) {
    int descriptor = _open_osfhandle((intptr_t)handle, (writing ? _O_WRONLY : _O_RDONLY) | _O_BINARY);
    if (descriptor < 0) {
        *out_of_memory = spisor_is_memory_errno(errno);
        CloseHandle(handle);
        return NULL;
    }
    FILE *file = _fdopen(descriptor, writing ? "wb" : "rb");
    if (file == NULL) {
        *out_of_memory = spisor_is_memory_errno(errno);
        _close(descriptor);
    }
    return file;
}

/**
 * The handle of the file at path, tried for a second while another program holds it without sharing, as a scanner or a
 * backup does for a moment.
 */
static HANDLE opened_retrying(const wchar_t *path, DWORD access, DWORD disposition, DWORD flags) {
    HANDLE handle = INVALID_HANDLE_VALUE;
    for (int attempt = 1; handle == INVALID_HANDLE_VALUE; attempt++) {
        handle = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition,
                             FILE_ATTRIBUTE_NORMAL | flags, NULL);
        if (handle != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION || attempt == HELD_ATTEMPTS) {
            break;
        }
        Sleep(HELD_PAUSE_MILLISECONDS);
    }
    return handle;
}

static FILE *open_with(const char *path, int writing, DWORD disposition, DWORD flags, int *out_of_memory) {
    *out_of_memory = 0;
    if (!spisor_is_convertible_path(path)) {
        return NULL;
    }
    wchar_t *wide = spisor_wide_path(path);
    if (wide == NULL) {
        *out_of_memory = 1;
        return NULL;
    }
    HANDLE handle = opened_retrying(wide, writing ? GENERIC_WRITE : GENERIC_READ, disposition, flags);
    *out_of_memory = handle == INVALID_HANDLE_VALUE && spisor_is_memory_windows_error(GetLastError());
    spisor_memory_release(wide);
    return handle == INVALID_HANDLE_VALUE ? NULL : stream_of(handle, writing, out_of_memory);
}

FILE *spisor_windows_open(const char *path, int writing, int *out_of_memory) {
    return open_with(path, writing, writing ? CREATE_ALWAYS : OPEN_EXISTING, 0, out_of_memory);
}

/** @implNote CREATE_NEW alone follows a dangling link and creates its target; the flag makes the link itself stand. */
FILE *spisor_windows_create_new(const char *path, int *out_of_memory) {
    return open_with(path, 1, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, out_of_memory);
}

/** Whether destination can never be replaced by a rename, however long one waits: a directory or a read-only file. */
static int is_unreplaceable(const wchar_t *destination) {
    DWORD attributes = GetFileAttributesW(destination);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) != 0;
}

/** Whether a failed rename is worth trying again: the destination is held by another process for a moment. */
static int is_worth_retrying(DWORD error, const wchar_t *destination) {
    if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) {
        return 1;
    }
    return error == ERROR_ACCESS_DENIED && !is_unreplaceable(destination);
}

typedef int (*retry_test)(DWORD error, const wchar_t *destination);

static int move_wide_retrying(const wchar_t *from, const wchar_t *to, DWORD flags, retry_test worth_retrying) {
    int moved = 0;
    for (int attempt = 1; !moved; attempt++) {
        moved = MoveFileExW(from, to, flags) != 0;
        if (moved || attempt == HELD_ATTEMPTS || !worth_retrying(GetLastError(), to)) {
            break;
        }
        Sleep(HELD_PAUSE_MILLISECONDS);
    }
    return moved;
}

static int move_retrying(const char *from, const char *to, DWORD flags, retry_test worth_retrying) {
    wchar_t *wide_from = spisor_wide_path(from);
    wchar_t *wide_to = spisor_wide_path(to);
    int moved = wide_from != NULL && wide_to != NULL && move_wide_retrying(wide_from, wide_to, flags, worth_retrying);
    spisor_memory_release(wide_from);
    spisor_memory_release(wide_to);
    return moved;
}

/** Whether destination names an executable, which Windows refuses to replace while it runs as an image. */
static int is_executable_name(const wchar_t *destination) {
    size_t length = wcslen(destination);
    return length > 4 && _wcsicmp(destination + length - 4, L".exe") == 0;
}

#define MOST_SET_ASIDE 64
#define SET_ASIDE_ROOM 24

/** What name_set_aside writes for destination, freed; NULL when memory runs out. */
static wchar_t *set_aside_buffer(const wchar_t *destination) {
    return spisor_memory_allocate((wcslen(destination) + SET_ASIDE_ROOM) * sizeof(wchar_t));
}

/** Writes destination.old for number 0, else destination.old-<number>, to aside, a set_aside_buffer of it. */
static void name_set_aside(wchar_t *aside, const wchar_t *destination, int number) {
    size_t length = wcslen(destination) + SET_ASIDE_ROOM;
    if (number == 0) {
        swprintf(aside, length, L"%ls.old", destination);
    } else {
        swprintf(aside, length, L"%ls.old-%d", destination, number);
    }
}

/** Renames destination to the first set-aside name it can take, one still running from an earlier update kept. */
static int set_aside(const wchar_t *destination, wchar_t *aside) {
    for (int number = 0; number < MOST_SET_ASIDE; number++) {
        name_set_aside(aside, destination, number);
        if (MoveFileExW(destination, aside, MOVEFILE_REPLACE_EXISTING)) {
            return 1;
        }
    }
    return 0;
}

/**
 * Renames the running image destination aside, which Windows allows where it refuses to replace it, then
 * moves from into its place, putting the image back when that fails; 1 on success, 0 having changed nothing.
 */
static int replace_running_image(const char *from, const char *to) {
    wchar_t *wide_from = spisor_wide_path(from);
    wchar_t *wide_to = spisor_wide_path(to);
    wchar_t *aside = wide_to == NULL ? NULL : set_aside_buffer(wide_to);
    int moved = 0;
    if (wide_from != NULL && aside != NULL && set_aside(wide_to, aside)) {
        moved = MoveFileExW(wide_from, wide_to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!moved) {
            MoveFileExW(aside, wide_to, 0);
        }
    }
    spisor_memory_release(aside);
    spisor_memory_release(wide_to);
    spisor_memory_release(wide_from);
    return moved;
}

int spisor_windows_remove_set_aside(const char *path) {
    wchar_t *wide = spisor_wide_path(path);
    wchar_t *aside = wide == NULL ? NULL : set_aside_buffer(wide);
    int left = aside == NULL ? -1 : 0;
    for (int number = 0; aside != NULL && is_executable_name(wide) && number < MOST_SET_ASIDE; number++) {
        name_set_aside(aside, wide, number);
        DWORD attributes = GetFileAttributesW(aside);
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && !DeleteFileW(aside)) {
            left++;
        }
    }
    spisor_memory_release(aside);
    spisor_memory_release(wide);
    return left;
}

static int is_missing(const wchar_t *path) {
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES &&
           (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
}

/** Writes the name of what was set aside for destination and written last to aside, a set_aside_buffer; 0 for none. */
static int find_newest_set_aside(const wchar_t *destination, wchar_t *aside) {
    int newest = -1;
    FILETIME latest = {0, 0};
    for (int number = 0; number < MOST_SET_ASIDE; number++) {
        WIN32_FILE_ATTRIBUTE_DATA found;
        name_set_aside(aside, destination, number);
        if (GetFileAttributesExW(aside, GetFileExInfoStandard, &found) &&
            (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            (newest < 0 || CompareFileTime(&found.ftLastWriteTime, &latest) > 0)) {
            newest = number;
            latest = found.ftLastWriteTime;
        }
    }
    if (newest >= 0) {
        name_set_aside(aside, destination, newest);
    }
    return newest >= 0;
}

/**
 * Whether nothing stands at the executable path while something is set aside for it, moved back when restoring:
 * SPISOR_OK, SPISOR_REFUSED when not or it could not be moved, SPISOR_OUT_OF_MEMORY.
 */
static spisor_status only_set_aside(const char *path, int restoring) {
    wchar_t *wide = spisor_wide_path(path);
    wchar_t *aside = wide == NULL ? NULL : set_aside_buffer(wide);
    int only = aside != NULL && is_executable_name(wide) && is_missing(wide) && find_newest_set_aside(wide, aside) &&
               (!restoring || MoveFileExW(aside, wide, MOVEFILE_WRITE_THROUGH) != 0);
    spisor_status status = aside == NULL ? SPISOR_OUT_OF_MEMORY : only ? SPISOR_OK : SPISOR_REFUSED;
    spisor_memory_release(aside);
    spisor_memory_release(wide);
    return status;
}

spisor_status spisor_windows_is_only_set_aside(const char *path) {
    return only_set_aside(path, 0);
}

spisor_status spisor_windows_restore_set_aside(const char *path) {
    return only_set_aside(path, 1);
}

static int is_running_image_refusal(DWORD error, const char *to) {
    wchar_t *wide_to = spisor_wide_path(to);
    int image = wide_to != NULL && error == ERROR_ACCESS_DENIED && is_executable_name(wide_to) &&
                GetFileAttributesW(wide_to) != INVALID_FILE_ATTRIBUTES && !is_unreplaceable(wide_to);
    spisor_memory_release(wide_to);
    return image;
}

/** Whether path ends in .exe, in any case. */
static int names_an_executable(const char *path) {
    size_t length = strlen(path);
    return length > 4 && _stricmp(path + length - 4, ".exe") == 0;
}

int spisor_windows_is_ready_for(FILE *file, const char *path) {
    return !names_an_executable(path) || (fflush(file) == 0 && _commit(_fileno(file)) == 0);
}

int spisor_windows_move_over(const char *from, const char *to, int *out_of_memory) {
    int convertible = spisor_is_convertible_path(from) && spisor_is_convertible_path(to);
    wchar_t *wide_from = convertible ? spisor_wide_path(from) : NULL;
    wchar_t *wide_to = convertible ? spisor_wide_path(to) : NULL;
    *out_of_memory = convertible && (wide_from == NULL || wide_to == NULL);
    if (*out_of_memory) {
        spisor_memory_release(wide_to);
        spisor_memory_release(wide_from);
        return 0;
    }
    int moved = wide_from != NULL && wide_to != NULL &&
                MoveFileExW(wide_from, wide_to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    DWORD error = moved ? ERROR_SUCCESS : GetLastError();
    spisor_memory_release(wide_to);
    spisor_memory_release(wide_from);
    if (moved) {
        return 1;
    }
    if (is_running_image_refusal(error, to) && replace_running_image(from, to)) {
        return 1;
    }
    return move_retrying(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, is_worth_retrying);
}

/** Whether a failed directory move is worth trying again: a file inside the folder is held open for a moment. */
static int is_worth_retrying_directory(DWORD error, const wchar_t *destination) {
    (void)destination;
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED;
}

int spisor_windows_move_wide_over(const wchar_t *from, const wchar_t *to) {
    return move_wide_retrying(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, is_worth_retrying);
}

int spisor_windows_move_directory(const char *from, const char *to) {
    return move_retrying(from, to, 0, is_worth_retrying_directory);
}
#else
typedef int spisor_windows_file_is_windows_only;
#endif
