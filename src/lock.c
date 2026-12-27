#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "spisor/lock.h"
#include "allocation.h"
#include "lock_holder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

struct spisor_lock {
#if defined(_WIN32)
    HANDLE handle;
#else
    int descriptor;
#endif
    int is_noted;
};

/** @implNote Behind the first byte, the one the lock covers, which Windows lets nobody else read while it is held. */
#define HOLDER_OFFSET 1
#define HOLDER_CAPACITY 64

#if defined(_WIN32)

static spisor_status open_lock_file(const char *path, HANDLE *handle) {
    *handle = INVALID_HANDLE_VALUE;
    if (path == NULL || !spisor_is_convertible_path(path)) {
        return SPISOR_REFUSED;
    }
    wchar_t *wide = spisor_wide_path(path);
    if (wide == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    *handle = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                          NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return *handle == INVALID_HANDLE_VALUE ? SPISOR_REFUSED : SPISOR_OK;
}

/** Locks the whole file; SPISOR_NONE when flags forbid the wait another holder asks for. */
static spisor_status lock_handle(HANDLE handle, DWORD flags) {
    OVERLAPPED whole = {0};
    if (LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | flags, 0, 1, 0, &whole)) {
        return SPISOR_OK;
    }
    DWORD error = GetLastError();
    return flags != 0 && (error == ERROR_LOCK_VIOLATION || error == ERROR_IO_PENDING) ? SPISOR_NONE : SPISOR_REFUSED;
}

static spisor_status take_lock(const char *path, DWORD flags, spisor_lock **lock) {
    HANDLE handle;
    *lock = NULL;
    spisor_status status = open_lock_file(path, &handle);
    if (status != SPISOR_OK) {
        return status;
    }
    spisor_lock *taken = spisor_memory_allocate(sizeof *taken);
    status = taken == NULL ? SPISOR_OUT_OF_MEMORY : lock_handle(handle, flags);
    if (status != SPISOR_OK) {
        spisor_memory_release(taken);
        CloseHandle(handle);
        return status;
    }
    taken->handle = handle;
    taken->is_noted = 0;
    *lock = taken;
    return SPISOR_OK;
}

spisor_status spisor_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, 0, lock);
}

spisor_status spisor_try_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, LOCKFILE_FAIL_IMMEDIATELY, lock);
}

static void write_holder(spisor_lock *lock, const char *text) {
    OVERLAPPED place = {0};
    DWORD written = 0;
    place.Offset = HOLDER_OFFSET;
    lock->is_noted = WriteFile(lock->handle, text, (DWORD)strlen(text), &written, &place) != 0;
}

static size_t read_holder(const char *path, char *text, size_t capacity) {
    wchar_t *wide = path == NULL || !spisor_is_convertible_path(path) ? NULL : spisor_wide_path(path);
    HANDLE file = wide == NULL ? INVALID_HANDLE_VALUE
                               : CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                             NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    OVERLAPPED place = {0};
    DWORD length = 0;
    place.Offset = HOLDER_OFFSET;
    spisor_memory_release(wide);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    int is_read = ReadFile(file, text, (DWORD)capacity, &length, &place) != 0;
    CloseHandle(file);
    return is_read ? length : 0;
}

static unsigned long own_process_id(void) {
    return GetCurrentProcessId();
}

void spisor_unlock(spisor_lock *lock) {
    if (lock == NULL) {
        return;
    }
    if (lock->is_noted) {
        FILE_END_OF_FILE_INFO empty = {0};
        SetFileInformationByHandle(lock->handle, FileEndOfFileInfo, &empty, sizeof empty);
    }
    OVERLAPPED whole = {0};
    UnlockFileEx(lock->handle, 0, 1, 0, &whole);
    CloseHandle(lock->handle);
    spisor_memory_release(lock);
}

#else

/** Locks the whole file; SPISOR_NONE when flags forbid the wait another holder asks for. */
static spisor_status lock_exclusively(int descriptor, int flags) {
    int locked;
    do {
        locked = flock(descriptor, LOCK_EX | flags) == 0;
    } while (!locked && errno == EINTR);
    return locked ? SPISOR_OK : flags != 0 && errno == EWOULDBLOCK ? SPISOR_NONE : SPISOR_REFUSED;
}

static spisor_status take_lock(const char *path, int flags, spisor_lock **lock) {
    *lock = NULL;
    int descriptor = path == NULL ? -1 : open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (descriptor < 0) {
        return SPISOR_REFUSED;
    }
    spisor_lock *taken = spisor_memory_allocate(sizeof *taken);
    spisor_status status = taken == NULL ? SPISOR_OUT_OF_MEMORY : lock_exclusively(descriptor, flags);
    if (status != SPISOR_OK) {
        spisor_memory_release(taken);
        close(descriptor);
        return status;
    }
    taken->descriptor = descriptor;
    taken->is_noted = 0;
    *lock = taken;
    return SPISOR_OK;
}

spisor_status spisor_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, 0, lock);
}

spisor_status spisor_try_lock_file(const char *path, spisor_lock **lock) {
    return take_lock(path, LOCK_NB, lock);
}

static void write_holder(spisor_lock *lock, const char *text) {
    lock->is_noted = pwrite(lock->descriptor, text, strlen(text), HOLDER_OFFSET) > 0;
}

static size_t read_holder(const char *path, char *text, size_t capacity) {
    int file = path == NULL ? -1 : open(path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : pread(file, text, capacity, HOLDER_OFFSET);
    if (file >= 0) {
        close(file);
    }
    return length > 0 ? (size_t)length : 0;
}

static unsigned long own_process_id(void) {
    return (unsigned long)getpid();
}

void spisor_unlock(spisor_lock *lock) {
    if (lock == NULL) {
        return;
    }
    if (lock->is_noted) {
        (void)!ftruncate(lock->descriptor, 0);
    }
    flock(lock->descriptor, LOCK_UN);
    close(lock->descriptor);
    spisor_memory_release(lock);
}

#endif

void spisor_note_lock_holder(spisor_lock *lock, double started) {
    char text[HOLDER_CAPACITY];
    snprintf(text, sizeof text, "%lu %.17g\n", own_process_id(), started);
    write_holder(lock, text);
}

uint32_t spisor_lock_holder(const char *path, double *started) {
    char text[HOLDER_CAPACITY + 1];
    char *end;
    text[read_holder(path, text, HOLDER_CAPACITY)] = 0;
    unsigned long holder = strtoul(text, &end, 10);
    *started = strtod(end, NULL);
    return (uint32_t)holder;
}
