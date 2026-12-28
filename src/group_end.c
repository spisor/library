#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "group_end.h"

#include <errno.h>
#include <signal.h>
#include <time.h>

#include "late_reap.h"
#include "monotonic_clock.h"
#include "process_state.h"

#if defined(__linux__)
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#endif

#define LOOK_NANOSECONDS 2000000L

#if defined(__linux__)

#define GROUP_AFTER_STATE 2

/** The text of name's stat in *text: 1, 0 when there is no such process any more or it is another user's, -1 untold. */
static int read_stat(int processes, const char *name, char *text, size_t capacity) {
    char path[300];
    snprintf(path, sizeof path, "%s/stat", name);
    int file = openat(processes, path, O_RDONLY | O_CLOEXEC);
    ssize_t length = file < 0 ? -1 : read(file, text, capacity - 1);
    int error = errno;
    if (file >= 0) {
        close(file);
    }
    text[length < 0 ? 0 : length] = 0;
    if (length >= 0) {
        return 1;
    }
    return error == ENOENT || error == ESRCH || error == EACCES || error == EPERM ? 0 : -1;
}

static spisor_process_state look_at(int processes, const char *name, pid_t group) {
    char text[512];
    int told = read_stat(processes, name, text, sizeof text);
    const char *state = told > 0 ? spisor_state_in_stat(text) : NULL;
    const char *member_of = spisor_field_after_state(state, GROUP_AFTER_STATE);
    int is_member = member_of != NULL && strtol(member_of, NULL, 10) == (long)group;
    return told < 0 ? SPISOR_PROCESS_UNTOLD
           : is_member && !spisor_is_ended_state(state) ? SPISOR_PROCESS_RUNNING : SPISOR_PROCESS_ENDED;
}

/** The state of the group: running while one of it does, else untold when one could not be asked about. */
static spisor_process_state look_at_group(pid_t group) {
    DIR *processes = opendir("/proc");
    if (processes == NULL) {
        return SPISOR_PROCESS_UNTOLD;
    }
    spisor_process_state found = SPISOR_PROCESS_ENDED;
    const struct dirent *entry;
    errno = 0;
    while (found != SPISOR_PROCESS_RUNNING && (entry = readdir(processes)) != NULL) {
        if (entry->d_name[0] >= '1' && entry->d_name[0] <= '9') {
            spisor_process_state state = look_at(dirfd(processes), entry->d_name, group);
            found = state == SPISOR_PROCESS_ENDED ? found : state;
        }
        errno = 0;
    }
    found = found == SPISOR_PROCESS_ENDED && errno != 0 ? SPISOR_PROCESS_UNTOLD : found;
    closedir(processes);
    return found;
}

#elif defined(__APPLE__)

#define MOST_MEMBERS 1024

/** The state of the group: running while one of it does, else untold when one could not be asked about. */
static spisor_process_state look_at_group(pid_t group) {
    pid_t members[MOST_MEMBERS];
    errno = 0;
    int bytes = proc_listpids(PROC_PGRP_ONLY, (uint32_t)group, members, (int)sizeof members);
    int is_untold = (bytes <= 0 && errno != 0) || bytes >= (int)sizeof members;
    spisor_process_state found = is_untold ? SPISOR_PROCESS_UNTOLD : SPISOR_PROCESS_ENDED;
    int count = bytes > 0 ? bytes / (int)sizeof *members : 0;
    for (int index = 0; index < count && found != SPISOR_PROCESS_RUNNING; index++) {
        struct proc_bsdinfo told;
        spisor_process_state state = members[index] > 0 ? spisor_process_told(members[index], &told) : SPISOR_PROCESS_ENDED;
        found = state == SPISOR_PROCESS_ENDED ? found : state;
    }
    return found;
}

#else

/** @implNote No system but the two above is asked who is in a group. */
static spisor_process_state look_at_group(pid_t group) {
    (void)group;
    return SPISOR_PROCESS_UNTOLD;
}

#endif

static int is_empty(pid_t group) {
    return kill(-group, 0) != 0 && errno == ESRCH;
}

static int await_group(pid_t group, double until, int kills_again) {
    const struct timespec look = {0, LOOK_NANOSECONDS};
    while (!is_empty(group) && look_at_group(group) != SPISOR_PROCESS_ENDED) {
        if (spisor_monotonic_milliseconds() >= until) {
            return 0;
        }
        nanosleep(&look, NULL);
        if (kills_again) {
            kill(-group, SIGKILL);
        }
    }
    return 1;
}

int spisor_group_end(pid_t group, pid_t holder, double until) {
    kill(-group, SIGKILL);
#if defined(__APPLE__)
    int has_ended = await_group(group, until, 1);
    return spisor_reap_by(holder, until) && has_ended;
#else
    int is_reaped = spisor_reap_by(holder, until);
    return await_group(group, until, 0) && is_reaped;
#endif
}
