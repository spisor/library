#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "spisor/lock.h"
#include "allocation.h"
#include "lock_holder.h"
#include "lock_removal.h"
#include "spisor/file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"

typedef HANDLE open_file;
typedef wchar_t native_character;
#define NO_WAIT LOCKFILE_FAIL_IMMEDIATELY
#define DENIED_PAUSE_MILLISECONDS 25
/** A second, in the unit of QueryUnbiasedInterruptTime. */
#define LONGEST_DENIAL 10000000ULL
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

typedef int open_file;
typedef char native_character;
#define NO_WAIT LOCK_NB
#endif

struct spisor_lock {
    open_file file;
    int is_noted;
};

/** @implNote Behind the first byte, the one the lock covers, which Windows lets nobody else read while it is held. */
#define HOLDER_OFFSET 1
#define HOLDER_CAPACITY 64

/** To hold a lock, its file is made and a link to it followed; to remove it, neither. */
typedef enum lock_use { TO_HOLD, TO_REMOVE } lock_use;

/** What is at the path of a lock: no file, a link, or a file which, once locked, the path still names or not. */
typedef struct locked_state {
    int is_missing;
    int is_link;
    int is_at_path;
    int is_empty;
} locked_state;

#if defined(_WIN32)

/** Whether an open that failed may work in a moment; the clock is one no change of the time moves. */
static int is_passing_denial(DWORD error, ULONGLONG *since) {
    ULONGLONG now;
    if (error != ERROR_ACCESS_DENIED || !QueryUnbiasedInterruptTime(&now)) {
        return 0;
    }
    *since = *since == 0 ? now : *since;
    if (now - *since >= LONGEST_DENIAL) {
        return 0;
    }
    Sleep(DENIED_PAUSE_MILLISECONDS);
    return 1;
}

/**
 * The file at path, INVALID_HANDLE_VALUE with *error saying why there is none.
 *
 * @implNote Windows denies a file on its way out until the last who has it open closes it, as it does one nobody may
 * open, so a denial counts only once it has lasted a second.
 */
static HANDLE opened(const wchar_t *path, lock_use use, DWORD access, DWORD disposition, DWORD *error) {
    DWORD flags = FILE_ATTRIBUTE_NORMAL | (use == TO_REMOVE ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
    ULONGLONG since = 0;
    HANDLE file;
    do {
        file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, disposition,
                           flags, NULL);
        *error = file == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    } while (file == INVALID_HANDLE_VALUE && is_passing_denial(*error, &since));
    return file;
}

static int is_missing_error(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

/** Opens the lock file at path for use; else state says whether there is none, or a link that is not to be removed. */
static spisor_status open_lock_file(const native_character *path, lock_use use, open_file *file,
                                    locked_state *state) {
    DWORD error;
    BY_HANDLE_FILE_INFORMATION found = {0};
    *file = opened(path, use, GENERIC_READ | GENERIC_WRITE, use == TO_HOLD ? OPEN_ALWAYS : OPEN_EXISTING, &error);
    if (*file == INVALID_HANDLE_VALUE) {
        state->is_missing = use == TO_REMOVE && is_missing_error(error);
        return SPISOR_REFUSED;
    }
    int is_known = use == TO_HOLD || GetFileInformationByHandle(*file, &found);
    state->is_link = use == TO_REMOVE && is_known && (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    if (!is_known || state->is_link) {
        CloseHandle(*file);
        return SPISOR_REFUSED;
    }
    return SPISOR_OK;
}

/** Locks the whole file; SPISOR_NONE when flags forbid the wait another holder asks for. */
static spisor_status lock_exclusively(open_file file, int flags) {
    OVERLAPPED whole = {0};
    if (LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | (DWORD)flags, 0, 1, 0, &whole)) {
        return SPISOR_OK;
    }
    DWORD error = GetLastError();
    return flags != 0 && (error == ERROR_LOCK_VIOLATION || error == ERROR_IO_PENDING) ? SPISOR_NONE : SPISOR_REFUSED;
}

static int is_same_file(const BY_HANDLE_FILE_INFORMATION *left, const BY_HANDLE_FILE_INFORMATION *right) {
    return left->dwVolumeSerialNumber == right->dwVolumeSerialNumber && left->nFileIndexHigh == right->nFileIndexHigh &&
           left->nFileIndexLow == right->nFileIndexLow;
}

/** @implNote Both files are open while they are compared, as an index is given on once its file is gone. */
static spisor_status compare_with_path(const wchar_t *path, lock_use use, const BY_HANDLE_FILE_INFORMATION *locked,
                                       locked_state *state) {
    DWORD error;
    BY_HANDLE_FILE_INFORMATION named;
    HANDLE file = opened(path, use, 0, OPEN_EXISTING, &error);
    if (file == INVALID_HANDLE_VALUE) {
        return is_missing_error(error) ? SPISOR_OK : SPISOR_REFUSED;
    }
    int is_known = GetFileInformationByHandle(file, &named);
    state->is_at_path = is_known && is_same_file(locked, &named);
    CloseHandle(file);
    return is_known ? SPISOR_OK : SPISOR_REFUSED;
}

/** @implNote A deleted file is known by itself first, since its path may be denied for as long as it is open here. */
static spisor_status look_at_locked(const native_character *path, lock_use use, open_file file,
                                    locked_state *state) {
    FILE_STANDARD_INFO standard;
    BY_HANDLE_FILE_INFORMATION locked;
    if (!GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof standard) ||
        !GetFileInformationByHandle(file, &locked)) {
        return SPISOR_REFUSED;
    }
    state->is_empty = standard.EndOfFile.QuadPart == 0;
    return standard.DeletePending || standard.NumberOfLinks == 0 ? SPISOR_OK
                                                                 : compare_with_path(path, use, &locked, state);
}

static int delete_file(const native_character *path) {
    return DeleteFileW(path) != 0;
}

static void close_file(open_file file) {
    CloseHandle(file);
}

static void unlock_file(open_file file) {
    OVERLAPPED whole = {0};
    UnlockFileEx(file, 0, 1, 0, &whole);
}

static int write_at(open_file file, int offset, const char *text) {
    OVERLAPPED place = {0};
    DWORD written = 0;
    place.Offset = (DWORD)offset;
    return WriteFile(file, text, (DWORD)strlen(text), &written, &place) != 0;
}

static size_t read_at(open_file file, int offset, char *text, size_t capacity) {
    OVERLAPPED place = {0};
    DWORD length = 0;
    place.Offset = (DWORD)offset;
    return ReadFile(file, text, (DWORD)capacity, &length, &place) ? length : 0;
}

static void empty_file(open_file file) {
    FILE_END_OF_FILE_INFO empty = {0};
    SetFileInformationByHandle(file, FileEndOfFileInfo, &empty, sizeof empty);
}

static int open_to_read(const char *path, open_file *file) {
    wchar_t *wide = path == NULL || !spisor_is_convertible_path(path) ? NULL : spisor_wide_path(path);
    *file = wide == NULL ? INVALID_HANDLE_VALUE
                         : CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return *file != INVALID_HANDLE_VALUE;
}

static unsigned long own_process_id(void) {
    return GetCurrentProcessId();
}

#else

/** Opens the lock file at path for use; else state says whether there is none, or a link that is not to be removed. */
static spisor_status open_lock_file(const native_character *path, lock_use use, open_file *file,
                                    locked_state *state) {
    *file = open(path, O_RDWR | O_CLOEXEC | (use == TO_HOLD ? O_CREAT : O_NOFOLLOW), 0600);
    if (*file >= 0) {
        return SPISOR_OK;
    }
    int out_of_memory;
    state->is_missing = use == TO_REMOVE && errno == ENOENT;
    state->is_link = use == TO_REMOVE && !state->is_missing && spisor_is_link(path, &out_of_memory);
    return SPISOR_REFUSED;
}

/** Locks the whole file; SPISOR_NONE when flags forbid the wait another holder asks for. */
static spisor_status lock_exclusively(open_file file, int flags) {
    int locked;
    do {
        locked = flock(file, LOCK_EX | flags) == 0;
    } while (!locked && errno == EINTR);
    return locked ? SPISOR_OK : flags != 0 && errno == EWOULDBLOCK ? SPISOR_NONE : SPISOR_REFUSED;
}

static spisor_status look_at_locked(const native_character *path, lock_use use, open_file file,
                                    locked_state *state) {
    struct stat locked;
    struct stat named;
    if (fstat(file, &locked) != 0) {
        return SPISOR_REFUSED;
    }
    int is_named = (use == TO_HOLD ? stat(path, &named) : lstat(path, &named)) == 0;
    if (!is_named && errno != ENOENT) {
        return SPISOR_REFUSED;
    }
    state->is_at_path = is_named && named.st_dev == locked.st_dev && named.st_ino == locked.st_ino;
    state->is_empty = locked.st_size == 0;
    return SPISOR_OK;
}

static int delete_file(const native_character *path) {
    return unlink(path) == 0;
}

static void close_file(open_file file) {
    close(file);
}

static void unlock_file(open_file file) {
    flock(file, LOCK_UN);
}

static int write_at(open_file file, int offset, const char *text) {
    return pwrite(file, text, strlen(text), offset) > 0;
}

static size_t read_at(open_file file, int offset, char *text, size_t capacity) {
    ssize_t length = pread(file, text, capacity, offset);
    return length > 0 ? (size_t)length : 0;
}

static void empty_file(open_file file) {
    (void)!ftruncate(file, 0);
}

static int open_to_read(const char *path, open_file *file) {
    *file = path == NULL ? -1 : open(path, O_RDONLY | O_CLOEXEC);
    return *file >= 0;
}

static unsigned long own_process_id(void) {
    return (unsigned long)getpid();
}

#endif

/**
 * Opens and locks the file at path, *state then saying what it is.
 *
 * @implNote Whoever holds the lock may delete its file, and a user may move it or link elsewhere, and one that waited
 * on it then holds a file nobody else will open, while the next to come locks another. So a file that is no longer at
 * its path is let go, and the one that is there now is locked instead.
 */
static spisor_status lock_file_at(const native_character *path, lock_use use, int flags, open_file *file,
                                  locked_state *state) {
    spisor_status status = SPISOR_OK;
    state->is_missing = 0;
    state->is_link = 0;
    state->is_at_path = 0;
    while (status == SPISOR_OK && !state->is_at_path) {
        status = open_lock_file(path, use, file, state);
        if (status != SPISOR_OK) {
            return status;
        }
        status = lock_exclusively(*file, flags);
        status = status == SPISOR_OK ? look_at_locked(path, use, *file, state) : status;
        if (status != SPISOR_OK || !state->is_at_path) {
            close_file(*file);
        }
    }
    return status;
}

static spisor_status take_lock_at(const native_character *path, int flags, spisor_lock **lock) {
    locked_state state;
    spisor_lock *taken = spisor_memory_allocate(sizeof *taken);
    spisor_status status =
        taken == NULL ? SPISOR_OUT_OF_MEMORY : lock_file_at(path, TO_HOLD, flags, &taken->file, &state);
    if (status != SPISOR_OK) {
        spisor_memory_release(taken);
        return status;
    }
    taken->is_noted = 0;
    *lock = taken;
    return SPISOR_OK;
}

static spisor_status take_lock(const char *path, int flags, spisor_lock **lock) {
    *lock = NULL;
#if defined(_WIN32)
    if (path == NULL || !spisor_is_convertible_path(path)) {
        return SPISOR_REFUSED;
    }
    wchar_t *wide = spisor_wide_path(path);
    spisor_status status = wide == NULL ? SPISOR_OUT_OF_MEMORY : take_lock_at(wide, flags, lock);
    spisor_memory_release(wide);
    return status;
#else
    return path == NULL ? SPISOR_REFUSED : take_lock_at(path, flags, lock);
#endif
}

spisor_status spisor_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, 0, lock);
}

spisor_status spisor_try_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, NO_WAIT, lock);
}

void spisor_unlock(spisor_lock *lock) {
    if (lock == NULL) {
        return;
    }
    if (lock->is_noted) {
        empty_file(lock->file);
    }
    unlock_file(lock->file);
    close_file(lock->file);
    spisor_memory_release(lock);
}

void spisor_note_lock_holder(spisor_lock *lock, double started) {
    char text[HOLDER_CAPACITY];
    snprintf(text, sizeof text, "%lu %.17g\n", own_process_id(), started);
    lock->is_noted = write_at(lock->file, HOLDER_OFFSET, text);
}

static size_t read_holder(const char *path, char *text, size_t capacity) {
    open_file file;
    if (!open_to_read(path, &file)) {
        return 0;
    }
    size_t length = read_at(file, HOLDER_OFFSET, text, capacity);
    close_file(file);
    return length;
}

uint32_t spisor_lock_holder(const char *path, double *started) {
    char text[HOLDER_CAPACITY + 1];
    char *end;
    text[read_holder(path, text, HOLDER_CAPACITY)] = 0;
    unsigned long holder = strtoul(text, &end, 10);
    *started = strtod(end, NULL);
    return (uint32_t)holder;
}

/** Every character spisor_note_lock_holder writes. */
#define NOTE_CHARACTERS "0123456789.e+- \n"

/** @implNote A zero is found in the characters too, as their end: what the lock covers and a longer note left behind. */
static int is_of_a_note(const char *text, size_t length) {
    for (size_t index = 0; index < length; index++) {
        if (strchr(NOTE_CHARACTERS, text[index]) == NULL) {
            return 0;
        }
    }
    return 1;
}

/** Whether all the locked file holds is the note of a holder that ended without releasing it. */
static int holds_only_a_note(open_file file) {
    char text[HOLDER_OFFSET + HOLDER_CAPACITY + 1];
    size_t length = read_at(file, 0, text, sizeof text);
    return length > HOLDER_OFFSET && length < sizeof text && text[0] == 0 && is_of_a_note(text, length);
}

static const native_character *native_form(const spisor_prepared_path *prepared) {
#if defined(_WIN32)
    return prepared->wide;
#else
    return prepared->path;
#endif
}

spisor_lock_removal spisor_try_remove_lock_file(const spisor_prepared_path *prepared) {
    open_file file;
    locked_state state;
    const native_character *path = native_form(prepared);
    if (path == NULL) {
        return SPISOR_LOCK_REMOVED;
    }
    spisor_status locked = lock_file_at(path, TO_REMOVE, NO_WAIT, &file, &state);
    if (locked != SPISOR_OK) {
        return state.is_missing        ? SPISOR_LOCK_REMOVED
               : state.is_link         ? SPISOR_LOCK_IS_LINK
               : locked == SPISOR_NONE ? SPISOR_LOCK_HELD
                                       : SPISOR_LOCK_NOT_REMOVED;
    }
    spisor_lock_removal removal = !state.is_empty && !holds_only_a_note(file) ? SPISOR_LOCK_NOT_EMPTY
                                  : delete_file(path)                         ? SPISOR_LOCK_REMOVED
                                                                              : SPISOR_LOCK_NOT_REMOVED;
    unlock_file(file);
    close_file(file);
    return removal;
}
