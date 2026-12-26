#if defined(__linux__)
/** syscall, the one way to a process descriptor that every C library offers. */
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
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
#include <unistd.h>
#endif
#if defined(__linux__)
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#elif defined(__APPLE__)
#include <libproc.h>
#endif

#define LARGEST_PROCESS_ID 4294967295.0

#if defined(_WIN32)
#define LARGEST_USABLE_ID LARGEST_PROCESS_ID
/** 1601 to 1970 in the 100 nanoseconds a FILETIME counts. */
#define WINDOWS_TO_UNIX_TICKS 116444736000000000ULL
#define TICKS_PER_MICROSECOND 10
#define ENDED_EXIT_CODE 1
#else
#define LARGEST_USABLE_ID 2147483647.0
#endif
#if defined(__linux__)
#define STAT_CAPACITY 1024
/** Field 22 of /proc/<pid>/stat is the start, counted in clock ticks since boot; field 3 is the state. */
#define START_FIELD_AFTER_STATE 19
#define BOOT_ID_PATH "/proc/sys/kernel/random/boot_id"
#define BOOT_MARK_DIGITS 4
/** Above the ticks of 21 years at the usual 100 a second; with a mark of 16 bits a double still holds it exactly. */
#define TICKS_BELOW_BOOT_MARK 68719476736.0
#elif defined(__APPLE__)
#define MICROSECONDS_PER_SECOND 1000000.0
#endif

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

/** The start of the process behind a handle in whole microseconds, which a double holds exactly; 0 once it ended. */
static double start_of(HANDLE process) {
    FILETIME created;
    FILETIME ended;
    FILETIME kernel;
    FILETIME user;
    DWORD exit_code = 0;
    if (!GetExitCodeProcess(process, &exit_code) || exit_code != STILL_ACTIVE ||
        !GetProcessTimes(process, &created, &ended, &kernel, &user)) {
        return 0;
    }
    ULARGE_INTEGER ticks = {.LowPart = created.dwLowDateTime, .HighPart = created.dwHighDateTime};
    return (double)((ticks.QuadPart - WINDOWS_TO_UNIX_TICKS) / TICKS_PER_MICROSECOND);
}

static double process_start(double pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    double started = process == NULL ? 0 : start_of(process);
    if (process != NULL) {
        CloseHandle(process);
    }
    return started;
}

static int end_process(double pid, double started) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, (DWORD)pid);
    int ended = process != NULL && start_of(process) == started && TerminateProcess(process, ENDED_EXIT_CODE);
    if (process != NULL) {
        CloseHandle(process);
    }
    return ended;
}

#elif defined(__linux__)

static void read_text(const char *path, char *text, size_t capacity) {
    int file = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : read(file, text, capacity - 1);
    if (file >= 0) {
        close(file);
    }
    text[length < 0 ? 0 : length] = 0;
}

/**
 * Reads the first digits of the id the system gives each of its boots, as a number, 0 on one that gives none; 0 when it
 * gives one that cannot be read now, without which a start would pass for another's.
 */
static int read_boot_mark(double *mark) {
    char id[64];
    read_text(BOOT_ID_PATH, id, sizeof id);
    int is_read = id[0] != 0;
    id[BOOT_MARK_DIGITS] = 0;
    *mark = (double)strtoul(id, NULL, 16);
    return is_read || (access(BOOT_ID_PATH, F_OK) != 0 && errno == ENOENT);
}

/** What /proc says of the process after its parenthesised name, from its state on; NULL when it says nothing. */
static const char *read_state(double pid, char *text, size_t capacity) {
    char path[64];
    snprintf(path, sizeof path, "/proc/%.0f/stat", pid);
    read_text(path, text, capacity);
    const char *name_end = strrchr(text, ')');
    return name_end != NULL && name_end[1] == ' ' ? name_end + 2 : NULL;
}

/** Whether a process in this state ended and only waits to be reaped. */
static int is_ended_state(const char *state) {
    return state != NULL && (*state == 'Z' || *state == 'X');
}

static int has_ended(double pid) {
    char text[STAT_CAPACITY];
    return is_ended_state(read_state(pid, text, sizeof text));
}

static double process_start(double pid) {
    char text[STAT_CAPACITY];
    const char *field = read_state(pid, text, sizeof text);
    if (field == NULL || is_ended_state(field)) {
        return 0;
    }
    for (int index = 0; field != NULL && index < START_FIELD_AFTER_STATE; index++) {
        field = strchr(field, ' ');
        field = field == NULL ? NULL : field + 1;
    }
    double mark = 0;
    return field == NULL || !read_boot_mark(&mark) ? 0 : mark * TICKS_BELOW_BOOT_MARK + strtod(field, NULL);
}

static int end_process(double pid, double started) {
    int process = (int)syscall(SYS_pidfd_open, (pid_t)pid, 0);
    int ended = process >= 0 && process_start(pid) == started &&
                syscall(SYS_pidfd_send_signal, process, SIGKILL, NULL, 0) == 0;
    if (process >= 0) {
        close(process);
    }
    return ended;
}

#else

#if defined(__APPLE__)

/** Whether the process ended and only waits to be reaped, of which the system tells nothing but its id. */
static int has_ended(double pid) {
    struct proc_bsdinfo found;
    errno = 0;
    return proc_pidinfo((int)pid, PROC_PIDTBSDINFO, 0, &found, (int)sizeof found) <= 0 && errno == ESRCH;
}

static double process_start(double pid) {
    struct proc_bsdinfo found;
    int length = proc_pidinfo((int)pid, PROC_PIDTBSDINFO, 0, &found, (int)sizeof found);
    return length == (int)sizeof found
               ? (double)found.pbi_start_tvsec * MICROSECONDS_PER_SECOND + (double)found.pbi_start_tvusec
               : 0;
}

#else

static int has_ended(double pid) {
    (void)pid;
    return 0;
}

static double process_start(double pid) {
    (void)pid;
    return 0;
}

#endif

static int end_process(double pid, double started) {
    return process_start(pid) == started && kill((pid_t)pid, SIGKILL) == 0;
}

#endif

#if !defined(_WIN32)

int runtime_process_is_alive(double pid) {
    if (!is_process_id(pid) || pid > LARGEST_USABLE_ID) {
        return 0;
    }
    return (kill((pid_t)pid, 0) == 0 || errno == EPERM) && !has_ended(pid);
}

#endif

double runtime_own_process_id(void) {
#if defined(_WIN32)
    return (double)GetCurrentProcessId();
#else
    return (double)getpid();
#endif
}

double runtime_process_start(double pid) {
    return is_process_id(pid) && pid <= LARGEST_USABLE_ID ? process_start(pid) : 0;
}

int runtime_is_process(double pid, double started) {
    return started > 0 && runtime_process_start(pid) == started;
}

int runtime_may_be_process(double pid, double started) {
    double now = runtime_process_start(pid);
    return runtime_process_is_alive(pid) && (!(started > 0) || now == 0 || now == started);
}

int runtime_end_process(double pid, double started) {
    return started > 0 && is_process_id(pid) && pid <= LARGEST_USABLE_ID && end_process(pid, started);
}
