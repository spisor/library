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
#include <unistd.h>
#define current_process_id() ((double)getpid())
#define compare_paths strncmp
#endif

#define MET_PROCESSES 1024
#define END_MILLISECONDS 10000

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
    return build_folder(folder, sizeof folder) && read_process_image(pid, image, sizeof image) &&
           compare_paths(image, folder, strlen(folder)) == 0;
}

static int started_after_this_test(double started) {
    double own = runtime_process_start(current_process_id());
    return own > 0 && started >= own;
}

static int is_proven(long pid, double started) {
    return started > 0 && started_after_this_test(started) && runs_a_program_of_this_build(pid);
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

known_end end_met_process(long pid) {
    const met_process *known = met_under(pid);
    if (pid <= 0 || !is_met_running(pid)) {
        return KNOWN_GONE;
    }
    if (known == NULL || !is_proven(pid, known->started)) {
        return KNOWN_NOT_PROVEN;
    }
    return runtime_end_process((double)pid, known->started) && has_ended_within(pid, END_MILLISECONDS) ? KNOWN_ENDED
                                                                                                        : KNOWN_GONE;
}
