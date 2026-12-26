#if defined(_WIN32)
#include "windows_file.h"

#include <fcntl.h>
#include <io.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "allocation.h"
#include "file_replacement.h"
#include "memory_error.h"
#include "wide_path.h"

#define HELD_ATTEMPTS 40
#define HELD_PAUSE_MILLISECONDS 25
#define FILE_TIME_SECOND 10000000ULL
#define LONGEST_REPLACING FILE_TIME_SECOND
#define FRESH_REPLACEMENT (10 * FILE_TIME_SECOND)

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

static int was_written_lately(FILETIME written) {
    FILETIME now;
    GetSystemTimePreciseAsFileTime(&now);
    ULARGE_INTEGER from = {.LowPart = written.dwLowDateTime, .HighPart = written.dwHighDateTime};
    ULARGE_INTEGER to = {.LowPart = now.dwLowDateTime, .HighPart = now.dwHighDateTime};
    return from.QuadPart <= to.QuadPart && to.QuadPart - from.QuadPart < FRESH_REPLACEMENT;
}

/** The search for what may be a replacement for path, freed; NULL when memory ran out. */
static wchar_t *replacement_pattern(const wchar_t *path) {
    size_t length = wcslen(path);
    wchar_t *pattern = spisor_memory_allocate(length * sizeof(wchar_t) + sizeof SPISOR_REPLACEMENT_SUFFIX_PATTERN);
    if (pattern != NULL) {
        memcpy(pattern, path, length * sizeof(wchar_t));
        memcpy(pattern + length, SPISOR_REPLACEMENT_SUFFIX_PATTERN, sizeof SPISOR_REPLACEMENT_SUFFIX_PATTERN);
    }
    return spisor_reachable_path(pattern);
}

static const wchar_t *last_segment(const wchar_t *path) {
    const wchar_t *segment = path;
    for (const wchar_t *cursor = path; *cursor != L'\0'; cursor++) {
        segment = *cursor == L'\\' || *cursor == L'/' || *cursor == L':' ? cursor + 1 : segment;
    }
    return segment;
}

static int is_replacement_digit(wchar_t character) {
    return (character >= L'0' && character <= L'9') || (character >= L'a' && character <= L'f');
}

/**
 * Whether the name found is one a writer gives a replacement.
 *
 * @implNote A ? of a Windows search also stands for no character at all, so the search finds shorter names too.
 */
static int is_replacement_name(const wchar_t *name, const wchar_t *pattern) {
    size_t length = wcslen(name);
    const wchar_t *segment = last_segment(pattern);
    if (length < SPISOR_REPLACEMENT_SUFFIX_LENGTH || length != wcslen(segment)) {
        return 0;
    }
    for (size_t index = length - SPISOR_REPLACEMENT_SUFFIX_LENGTH; index < length; index++) {
        if (segment[index] == L'?' ? !is_replacement_digit(name[index]) : name[index] != segment[index]) {
            return 0;
        }
    }
    return 1;
}

static int is_fresh_replacement(const WIN32_FIND_DATAW *found, const wchar_t *pattern) {
    return (found->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && is_replacement_name(found->cFileName, pattern) &&
           was_written_lately(found->ftLastWriteTime);
}

/** Whether a replacement matching pattern was written lately; an older one was left behind by a writer that died. */
static int has_fresh_replacement(const wchar_t *pattern) {
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern, &found);
    int is_fresh = 0;
    for (int more = search != INVALID_HANDLE_VALUE; more && !is_fresh; more = FindNextFileW(search, &found)) {
        is_fresh = is_fresh_replacement(&found, pattern);
    }
    if (search != INVALID_HANDLE_VALUE) {
        FindClose(search);
    }
    return is_fresh;
}

/** Whether a look that failed so may have met a file being replaced: Windows denies the old one on its way out. */
static int is_failure_of_a_replacing(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_ACCESS_DENIED;
}

/** A wait for a file being replaced: zero before the first look that failed. */
typedef struct replacing_wait {
    ULONGLONG since;
    int is_settled;
} replacing_wait;

/** Whether the wait has lasted as long as it may, by a clock no change of the time moves and no sleep of the machine. */
static int is_waited_out(replacing_wait *wait) {
    ULONGLONG now;
    QueryUnbiasedInterruptTime(&now);
    wait->since = wait->since == 0 ? now : wait->since;
    return now - wait->since >= LONGEST_REPLACING;
}

/**
 * Whether a file has to be looked for again after a look that failed: while a replacement for it stands beside it, and
 * once more after none does or it was waited out. 0 with the last error telling so when memory ran out.
 *
 * @implNote No Windows rename replaces a file in one step for those who look: the name is free for a moment before the
 * new file takes it, and until then that file stands under the name spisor_temporary_path_for gave it.
 */
static int is_worth_another_look(const wchar_t *path, replacing_wait *wait) {
    if (wait->is_settled || !is_failure_of_a_replacing(GetLastError())) {
        return 0;
    }
    wchar_t *pattern = replacement_pattern(path);
    if (pattern == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    wait->is_settled = !has_fresh_replacement(pattern) || is_waited_out(wait);
    spisor_memory_release(pattern);
    if (!wait->is_settled) {
        Sleep(HELD_PAUSE_MILLISECONDS);
    }
    return 1;
}

unsigned long spisor_windows_attributes(const wchar_t *path) {
    replacing_wait wait = {0, 0};
    DWORD attributes = GetFileAttributesW(path);
    while (attributes == INVALID_FILE_ATTRIBUTES && is_worth_another_look(path, &wait)) {
        attributes = GetFileAttributesW(path);
    }
    return attributes;
}

static int is_held(int attempt) {
    if (GetLastError() != ERROR_SHARING_VIOLATION || attempt == HELD_ATTEMPTS) {
        return 0;
    }
    Sleep(HELD_PAUSE_MILLISECONDS);
    return 1;
}

void *spisor_windows_handle(const wchar_t *path, unsigned long access, unsigned long disposition, unsigned long flags) {
    HANDLE handle;
    replacing_wait wait = {0, 0};
    int attempt = 0;
    do {
        attempt++;
        handle = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition,
                             FILE_ATTRIBUTE_NORMAL | flags, NULL);
    } while (handle == INVALID_HANDLE_VALUE && (is_held(attempt) || is_worth_another_look(path, &wait)));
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
    HANDLE handle = spisor_windows_handle(wide, writing ? GENERIC_WRITE : GENERIC_READ, disposition, flags);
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

/** Gives destination the first set-aside name it can take as a second one; 0 where the disk gives a file one name only. */
static int link_aside(const wchar_t *destination, wchar_t *aside) {
    for (int number = 0; number < MOST_SET_ASIDE; number++) {
        name_set_aside(aside, destination, number);
        DeleteFileW(aside);
        if (CreateHardLinkW(aside, destination, NULL)) {
            return 1;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            return 0;
        }
    }
    return 0;
}

/**
 * Moves from over the running image to in one step, so that whoever starts it meanwhile finds one or the other; 1 on
 * success, 0 having changed nothing.
 *
 * @implNote Windows refuses to replace the only name of a running image, but not one of two. The second name is deleted
 * at the end, which Windows refuses in turn when the image does run.
 */
static int replace_linked_image(const wchar_t *from, const wchar_t *to, wchar_t *aside) {
    if (!link_aside(to, aside)) {
        return 0;
    }
    int moved = move_wide_retrying(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH, is_worth_retrying);
    DeleteFileW(aside);
    return moved;
}

/**
 * Renames the running image to aside, which Windows allows on every disk, then moves from into its place, putting the
 * image back when that fails; 1 on success, 0 having changed nothing. Nothing stands at to in between.
 */
static int replace_renamed_image(const wchar_t *from, const wchar_t *to, wchar_t *aside) {
    if (!set_aside(to, aside)) {
        return 0;
    }
    int moved = MoveFileExW(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!moved) {
        MoveFileExW(aside, to, 0);
    }
    return moved;
}

static int replace_running_image(const char *from, const char *to) {
    wchar_t *wide_from = spisor_wide_path(from);
    wchar_t *wide_to = spisor_wide_path(to);
    wchar_t *aside = wide_to == NULL ? NULL : set_aside_buffer(wide_to);
    int moved = wide_from != NULL && aside != NULL &&
                (replace_linked_image(wide_from, wide_to, aside) || replace_renamed_image(wide_from, wide_to, aside));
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
