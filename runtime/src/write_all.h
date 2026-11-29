#ifndef RUNTIME_WRITE_ALL_H
#define RUNTIME_WRITE_ALL_H

#include <stddef.h>

#if defined(_WIN32)
#include <windows.h>

#define RUNTIME_LARGEST_WRITE 0x40000000u

/** Writes all `length` bytes to `handle`, in chunks one WriteFile takes: 1, or 0 when a write fails. */
static inline int runtime_write_all(HANDLE handle, const void *bytes, size_t length) {
    const char *cursor = bytes;
    size_t written = 0;
    while (written < length) {
        DWORD chunk = length - written > RUNTIME_LARGEST_WRITE ? RUNTIME_LARGEST_WRITE : (DWORD)(length - written);
        DWORD wrote = 0;
        if (!WriteFile(handle, cursor + written, chunk, &wrote, NULL) || wrote == 0) {
            return 0;
        }
        written += wrote;
    }
    return 1;
}
#else
#include <errno.h>
#include <unistd.h>

/**
 * Writes all `length` bytes to `descriptor`, retrying a write a signal interrupted: 1, or 0 when a write fails.
 *
 * @implNote Calls nothing but write, so a forked child may use it before it execs.
 */
static inline int runtime_write_all(int descriptor, const void *bytes, size_t length) {
    const char *cursor = bytes;
    size_t written = 0;
    while (written < length) {
        ssize_t wrote = write(descriptor, cursor + written, length - written);
        if (wrote < 0 && errno == EINTR) {
            continue;
        }
        if (wrote <= 0) {
            return 0;
        }
        written += (size_t)wrote;
    }
    return 1;
}
#endif

#endif
