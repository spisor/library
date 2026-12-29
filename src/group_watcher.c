#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "group_watcher.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "group_end.h"
#include "late_reap.h"
#include "monotonic_clock.h"

#if defined(__linux__)
#include <sys/syscall.h>
#endif

#define LAST_SIGNAL 64
#define FALLBACK_DESCRIPTOR_LIMIT 65536

/**
 * @implNote pipe2 makes both ends close-on-exec at once where it exists, so no program another thread starts meanwhile
 * carries the write end away and holds the watcher back after this process ends; elsewhere that gap remains.
 */
static int close_on_exec_pipe(int ends[2]) {
#if defined(__linux__)
    return pipe2(ends, O_CLOEXEC) == 0;
#else
    if (pipe(ends) != 0) {
        return 0;
    }
    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0) {
        int error = errno;
        close(ends[0]);
        close(ends[1]);
        errno = error;
        return 0;
    }
    return 1;
#endif
}

/** Closes every descriptor from first up to, not including, end. */
static void close_from(int first, int end) {
#if defined(__linux__) && defined(SYS_close_range)
    if (first >= end || syscall(SYS_close_range, (unsigned)first, (unsigned)end - 1u, 0u) == 0) {
        return;
    }
#endif
    for (int descriptor = first; descriptor < end; descriptor++) {
        close(descriptor);
    }
}

static int descriptor_limit(void) {
    long limit = sysconf(_SC_OPEN_MAX);
    return limit > 0 && limit <= INT_MAX ? (int)limit : FALLBACK_DESCRIPTOR_LIMIT;
}

/**
 * The watcher itself: keeps only its end of the pipe, so it holds none of this process's files, sockets or other
 * pipes open, ignores every signal it can, so a signal the action sends its own group leaves it standing, and once the
 * pipe ends kills the group, itself with it.
 *
 * @implNote It kills only when it stands in the group, which this process also puts it in before letting it go, so a
 * watcher whose host died before either move never signals the group it was forked in.
 */
static void watch(pid_t group, int pipe_end, int limit) {
    close_from(0, pipe_end);
    close_from(pipe_end + 1, limit);
    struct sigaction ignored;
    memset(&ignored, 0, sizeof ignored);
    ignored.sa_handler = SIG_IGN;
    for (int signal_number = 1; signal_number <= LAST_SIGNAL; signal_number++) {
        sigaction(signal_number, &ignored, NULL);
    }
    setpgid(0, group);
    char byte;
    ssize_t read_now;
    while ((read_now = read(pipe_end, &byte, 1)) > 0 || (read_now < 0 && errno == EINTR)) {
    }
    if (getpgrp() == group) {
        kill(0, SIGKILL);
    }
    _exit(0);
}

/** Reaps a watcher whose pipe is closed, which ends it even where no signal reaches it. */
static void reap(pid_t pid) {
    (void)spisor_reap_by(pid, spisor_monotonic_milliseconds() + SPISOR_ENDING_MILLISECONDS);
}

int spisor_group_watcher_start(pid_t group, spisor_group_watcher *watcher) {
    watcher->pid = 0;
    watcher->pipe = -1;
    int ends[2];
    if (!close_on_exec_pipe(ends)) {
        return 0;
    }
    int limit = descriptor_limit();
    pid_t pid = fork();
    if (pid == 0) {
        watch(group, ends[0], limit);
    }
    int error = errno;
    close(ends[0]);
    if (pid > 0 && setpgid(pid, group) != 0) {
        error = errno;
        close(ends[1]);
        reap(pid);
        pid = -1;
    } else if (pid < 0) {
        close(ends[1]);
    }
    if (pid < 0) {
        errno = error;
        return 0;
    }
    watcher->pid = pid;
    watcher->pipe = ends[1];
    watcher->group = group;
    return 1;
}

static void forget(spisor_group_watcher *watcher) {
    close(watcher->pipe);
    watcher->pid = 0;
    watcher->pipe = -1;
}

int spisor_group_watcher_release(spisor_group_watcher *watcher, double until) {
    if (watcher->pid <= 0) {
        return 1;
    }
    int has_ended = spisor_group_end(watcher->group, watcher->pid, until);
    forget(watcher);
    return has_ended;
}

void spisor_group_watcher_let_go(spisor_group_watcher *watcher) {
    pid_t pid = watcher->pid;
    if (pid > 0) {
        kill(pid, SIGKILL);
        forget(watcher);
        reap(pid);
    }
}
