#ifndef SPISOR_GROUP_WATCHER_H
#define SPISOR_GROUP_WATCHER_H

#include <sys/types.h>

/**
 * A process in a run's process group that kills the whole group once its pipe reaches its end, which happens when the
 * run lets it go or when this process ends however it ends, a hard kill included: the POSIX half of what a job closing
 * does on Windows. `pid` is 0 while there is none.
 */
typedef struct spisor_group_watcher {
    pid_t pid;
    int pipe;
    pid_t group;
} spisor_group_watcher;

/**
 * Starts a watcher in `group`, a group whose leader this process started and has not reaped: 0 with the errno when it
 * could not be started, the group left as it was.
 *
 * @implNote It is forked, not executed, so no program has to be found or installed for it; between its fork and its
 * end it makes only async-signal-safe calls, as a fork of a threaded process must.
 */
int spisor_group_watcher_start(pid_t group, spisor_group_watcher *watcher);

/**
 * Kills whatever of the watcher's group still runs, waits until it has ended (group_end.h) and reaps the watcher;
 * nothing for none.
 *
 * @implNote This process kills the group itself, before it reaps the watcher, whose entry, a zombie at worst, keeps the
 * group's id from naming another group meanwhile. On macOS a group stop can miss a process its member was forking as
 * the stop landed, and a cancel's stop kills the watcher too, so this sweep, made once the run's child is reaped and
 * so done forking, is what reaches it.
 */
void spisor_group_watcher_release(spisor_group_watcher *watcher);

/** Ends the watcher alone, so what still runs of its group goes on; nothing for none. */
void spisor_group_watcher_let_go(spisor_group_watcher *watcher);

#endif
