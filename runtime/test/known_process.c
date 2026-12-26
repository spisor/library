#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _XOPEN_SOURCE 700
#endif

#include "known_process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "file_times.h"
#include "pause.h"
#include "process_alive.h"
#include "process_image.h"

#if defined(_WIN32)
#include <windows.h>
#define current_process_id() ((double)GetCurrentProcessId())
#define compare_paths _strnicmp
#else
#include <limits.h>
#include <signal.h>
#include <unistd.h>
#define current_process_id() ((double)getpid())
#define compare_paths strncmp
#endif

#define MET_PROCESSES 1024
#define END_MILLISECONDS 10000
/** How long a process that cannot be proven is given to turn out to be ending. */
#define ENDING_MILLISECONDS 1000

typedef struct met_process {
    long pid;
    double started;
} met_process;

static met_process met[MET_PROCESSES];
static size_t met_count = 0;

static met_process *met_under(long pid) {
    for (size_t index = 0; index < met_count; index++) {
        if (met[index].pid == pid) {
            return &met[index];
        }
    }
    return NULL;
}

void forget_met_processes(void) {
    met_count = 0;
}

int is_met_running(long pid) {
    const met_process *known = met_under(pid);
    return known == NULL ? runtime_process_is_alive((double)pid) : runtime_is_process((double)pid, known->started);
}

/** The build folder as the system names it, ended by a slash; 0 when it has no such name. */
static int build_folder(char *folder, size_t capacity) {
#if defined(_WIN32)
    int written = snprintf(folder, capacity, "%s/", TEST_BUILD_FOLDER);
#else
    char resolved[PATH_MAX];
    int written = realpath(TEST_BUILD_FOLDER, resolved) == NULL ? -1 : snprintf(folder, capacity, "%s/", resolved);
#endif
    return written > 0 && (size_t)written < capacity;
}

static int runs_a_program_of_this_build(long pid) {
    char folder[4200];
    char image[4096];
    return build_folder(folder, sizeof folder) && runtime_read_process_image(pid, image, sizeof image) &&
           compare_paths(image, folder, strlen(folder)) == 0;
}

static int started_after_this_test(double started) {
    double own = runtime_process_start(current_process_id());
    return own > 0 && started >= own;
}

static int is_proven(long pid, double started) {
    return started > 0 && started_after_this_test(started) && runs_a_program_of_this_build(pid);
}

void meet_noted_process(long pid, double started) {
    met_process *known = met_under(pid);
    if (known != NULL) {
        known->started = started;
    } else if (pid > 0 && met_count < MET_PROCESSES) {
        met[met_count++] = (met_process){pid, started};
    }
}

void meet_process(long pid) {
    double started = runtime_process_start((double)pid);
    met_process *known = met_under(pid);
    if (known != NULL && is_proven(pid, started)) {
        known->started = started;
    } else if (pid > 0 && known == NULL && met_count < MET_PROCESSES) {
        met[met_count++] = (met_process){pid, started};
    }
}

#if defined(_WIN32)

/** @implNote Windows tells an exit code before the process let go of its files, which a test removes next. */
static int end_and_await(long pid, double started) {
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    int ended = runtime_end_process((double)pid, started);
    if (process != NULL) {
        ended = ended && WaitForSingleObject(process, END_MILLISECONDS) == WAIT_OBJECT_0;
        CloseHandle(process);
    }
    return ended;
}

#else

static int has_ended_within(long pid, double milliseconds) {
    double since = runtime_now_milliseconds();
    while (is_met_running(pid)) {
        if (runtime_now_milliseconds() - since > milliseconds) {
            return 0;
        }
        runtime_pause_milliseconds(10);
    }
    return 1;
}

static int end_and_await(long pid, double started) {
    return runtime_end_process((double)pid, started) && has_ended_within(pid, END_MILLISECONDS);
}

#endif

/** @implNote A program that ends lets go of its image, by which it is proven, a moment before it is gone. */
static int is_proven_or_gone(long pid, double started) {
    double since = runtime_now_milliseconds();
    while (is_met_running(pid) && !is_proven(pid, started)) {
        if (runtime_now_milliseconds() - since > ENDING_MILLISECONDS) {
            return 0;
        }
        runtime_pause_milliseconds(1);
    }
    return 1;
}

known_end end_met_process(long pid) {
    const met_process *known = met_under(pid);
    if (pid <= 0 || !is_met_running(pid)) {
        return KNOWN_GONE;
    }
    if (known == NULL || !is_proven_or_gone(pid, known->started)) {
        return KNOWN_NOT_PROVEN;
    }
    return end_and_await(pid, known->started) ? KNOWN_ENDED : KNOWN_GONE;
}

#if defined(_WIN32)

/** @implNote The handle is open while the proof is looked at, so the id cannot be given on before it is used. */
static int tell_to_stand(HANDLE process, int still) {
    typedef LONG(NTAPI * whole_process)(HANDLE);
    whole_process change = (whole_process)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll"),
                                                                        still ? "NtSuspendProcess" : "NtResumeProcess");
    return change != NULL && change(process) >= 0;
}

known_end hold_met_process(long pid, int still) {
    const met_process *known = met_under(pid);
    HANDLE process = OpenProcess(PROCESS_SUSPEND_RESUME, FALSE, (DWORD)pid);
    int runs = process != NULL && is_met_running(pid);
    int proven = runs && known != NULL && is_proven(pid, known->started);
    int told = proven && tell_to_stand(process, still);
    if (process != NULL) {
        CloseHandle(process);
    }
    return told ? KNOWN_TOLD : runs && !proven ? KNOWN_NOT_PROVEN : KNOWN_GONE;
}

#else

/** @implNote Proof and signal stand next to each other, and an id comes round only after all others were used. */
known_end hold_met_process(long pid, int still) {
    const met_process *known = met_under(pid);
    int runs = is_met_running(pid);
    int proven = runs && known != NULL && is_proven(pid, known->started);
    int told = proven && kill((pid_t)pid, still ? SIGSTOP : SIGCONT) == 0;
    return told ? KNOWN_TOLD : runs && !proven ? KNOWN_NOT_PROVEN : KNOWN_GONE;
}

#endif
