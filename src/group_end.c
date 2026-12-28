#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "group_end.h"

#include <signal.h>
#include <time.h>

#include "monotonic_clock.h"

#if defined(__linux__)
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <sys/proc.h>
#include <sys/proc_info.h>
#endif

#define ENDING_MILLISECONDS 5000
#define LOOK_NANOSECONDS 2000000L

#if defined(__linux__)

/** Whether the process /proc lists as name is of the group and has not ended. */
static int is_running_member(int processes, const char *name, pid_t group) {
    char path[300];
    char text[512];
    snprintf(path, sizeof path, "%s/stat", name);
    int file = openat(processes, path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? 0 : read(file, text, sizeof text - 1);
    if (file >= 0) {
        close(file);
    }
    text[length < 0 ? 0 : length] = 0;
    const char *name_end = strrchr(text, ')');
    char state = 0;
    long parent = 0;
    long member_of = 0;
    return name_end != NULL && sscanf(name_end + 1, " %c %ld %ld", &state, &parent, &member_of) == 3 &&
           member_of == (long)group && state != 'Z' && state != 'X';
}

static int has_running_member(pid_t group) {
    DIR *processes = opendir("/proc");
    int found = 0;
    const struct dirent *entry;
    while (processes != NULL && !found && (entry = readdir(processes)) != NULL) {
        found = entry->d_name[0] >= '1' && entry->d_name[0] <= '9' &&
                is_running_member(dirfd(processes), entry->d_name, group);
    }
    if (processes != NULL) {
        closedir(processes);
    }
    return found;
}

#elif defined(__APPLE__)

#define MOST_MEMBERS 1024

/** @implNote The system tells nothing but its id of a process that ended and waits to be reaped. */
static int has_running_member(pid_t group) {
    pid_t members[MOST_MEMBERS];
    int bytes = proc_listpids(PROC_PGRP_ONLY, (uint32_t)group, members, (int)sizeof members);
    int count = bytes > 0 ? bytes / (int)sizeof *members : 0;
    int found = 0;
    for (int index = 0; index < count && !found; index++) {
        struct proc_bsdinfo told;
        found = members[index] > 0 &&
                proc_pidinfo(members[index], PROC_PIDTBSDINFO, 0, &told, (int)sizeof told) == (int)sizeof told &&
                told.pbi_status != SZOMB;
    }
    return found;
}

#else

/** @implNote No system but the two above is asked who is in a group, so there the kill alone has to do. */
static int has_running_member(pid_t group) {
    (void)group;
    return 0;
}

#endif

void spisor_group_end(pid_t group) {
    const struct timespec look = {0, LOOK_NANOSECONDS};
    double until = spisor_monotonic_milliseconds() + ENDING_MILLISECONDS;
    kill(-group, SIGKILL);
    while (has_running_member(group) && spisor_monotonic_milliseconds() < until) {
        nanosleep(&look, NULL);
        kill(-group, SIGKILL);
    }
}
