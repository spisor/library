#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "process_alive.h"

#include <math.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#endif
#if defined(__linux__)
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#endif

#define LARGEST_PROCESS_ID 4294967295.0

static int is_process_id(double pid) {
    return pid > 0 && pid <= LARGEST_PROCESS_ID && floor(pid) == pid;
}

#if defined(_WIN32)

int runtime_process_is_alive(double pid) {
    if (!is_process_id(pid)) {
        return 0;
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (process == NULL) {
        return GetLastError() != ERROR_INVALID_PARAMETER;
    }
    DWORD exit_code = 0;
    int alive = GetExitCodeProcess(process, &exit_code) && exit_code == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
}

#elif defined(__linux__)

/** Whether the process ended and only waits to be reaped, its state the letter after its parenthesised name. */
static int has_ended(double pid) {
    char path[64];
    char text[512];
    snprintf(path, sizeof path, "/proc/%.0f/stat", pid);
    int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : read(file, text, sizeof text - 1);
    if (file >= 0) {
        close(file);
    }
    text[length < 0 ? 0 : length] = 0;
    const char *name_end = strrchr(text, ')');
    return name_end != NULL && name_end[1] == ' ' && (name_end[2] == 'Z' || name_end[2] == 'X');
}

#else

static int has_ended(double pid) {
    (void)pid;
    return 0;
}

#endif

#if !defined(_WIN32)

int runtime_process_is_alive(double pid) {
    if (!is_process_id(pid) || pid > 2147483647.0) {
        return 0;
    }
    return (kill((pid_t)pid, 0) == 0 || errno == EPERM) && !has_ended(pid);
}

#endif
