#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "spisor/lock.h"
#include "allocation.h"
#include "lock_holder.h"
#include "lock_removal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"

typedef HANDLE open_file;
typedef wchar_t native_character;
#define NO_WAIT LOCKFILE_FAIL_IMMEDIATELY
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

/** What is at the path of a lock: no file, or a file which, once locked, the path still names or not. */
typedef struct locked_state {
    int is_missing;
    int is_at_path;
    int is_empty;
} locked_state;

#if defined(_WIN32)

/** Opens the lock file at path, making it when is_made is set; else state says when there is none. */
static spisor_status open_lock_file(const native_character *path, int is_made, open_file *file, locked_state *state) {
    *file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, is_made ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (*file != INVALID_HANDLE_VALUE) {
        return SPISOR_OK;
    }
    DWORD error = GetLastError();
    state->is_missing = !is_made && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND);
    return SPISOR_REFUSED;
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

/** @implNote Windows says of an open file itself that it was deleted, and a lock file is never renamed. */
static spisor_status look_at_locked(const native_character *path, open_file file, locked_state *state) {
    FILE_STANDARD_INFO standard;
    (void)path;
    if (!GetFileInformationByHandleEx(file, FileStandardInfo, &standard, sizeof standard)) {
        return SPISOR_REFUSED;
    }
    state->is_at_path = !standard.DeletePending && standard.NumberOfLinks > 0;
    state->is_empty = standard.EndOfFile.QuadPart == 0;
    return SPISOR_OK;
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

/** Opens the lock file at path, making it when is_made is set; else state says when there is none. */
static spisor_status open_lock_file(const native_character *path, int is_made, open_file *file, locked_state *state) {
    *file = open(path, O_RDWR | O_CLOEXEC | (is_made ? O_CREAT : 0), 0600);
    if (*file >= 0) {
        return SPISOR_OK;
    }
    state->is_missing = !is_made && errno == ENOENT;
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

static spisor_status look_at_locked(const native_character *path, open_file file, locked_state *state) {
    struct stat locked;
    struct stat named;
    if (fstat(file, &locked) != 0) {
        return SPISOR_REFUSED;
    }
    int is_named = stat(path, &named) == 0;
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
 * @implNote Whoever holds the lock may delete its file, and one that waited on it then holds a file nobody else will
 * open, while the next to come locks a new one. So a file that is no longer at its path is let go, and the one that is
 * there now is locked instead.
 */
static spisor_status lock_file_at(const native_character *path, int is_made, int flags, open_file *file,
                                  locked_state *state) {
    spisor_status status = SPISOR_OK;
    state->is_missing = 0;
    state->is_at_path = 0;
    while (status == SPISOR_OK && !state->is_at_path) {
        status = open_lock_file(path, is_made, file, state);
        if (status != SPISOR_OK) {
            return status;
        }
        status = lock_exclusively(*file, flags);
        status = status == SPISOR_OK ? look_at_locked(path, *file, state) : status;
        if (status != SPISOR_OK || !state->is_at_path) {
            close_file(*file);
        }
    }
    return status;
}

static spisor_status take_lock_at(const native_character *path, int flags, spisor_lock **lock) {
    locked_state state;
    spisor_lock *taken = spisor_memory_allocate(sizeof *taken);
    spisor_status status = taken == NULL ? SPISOR_OUT_OF_MEMORY : lock_file_at(path, 1, flags, &taken->file, &state);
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

/** Whether all the locked file holds is the note of a holder that ended without releasing it. */
static int holds_only_a_note(open_file file) {
    char text[HOLDER_OFFSET + HOLDER_CAPACITY + 1];
    size_t length = read_at(file, 0, text, sizeof text);
    return length > HOLDER_OFFSET && length < sizeof text && text[0] == 0;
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
    spisor_status locked = lock_file_at(path, 0, NO_WAIT, &file, &state);
    if (locked != SPISOR_OK) {
        return state.is_missing        ? SPISOR_LOCK_REMOVED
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
