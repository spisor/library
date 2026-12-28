#ifndef SPISOR_SPAWN_POSIX_H
#define SPISOR_SPAWN_POSIX_H

#include <signal.h>
#include <spawn.h>
#include <sys/types.h>

/**
 * The signals this program held back when it was started, whatever a thread of it holds back since; in a library
 * loaded later, those the thread that loaded it held back.
 */
const sigset_t *spisor_start_signals(void);

/**
 * posix_spawn of executable, holding back spisor_start_signals and not what the calling thread does, which may take
 * none at all; leading a process group of its own when is_grouped. 0 or the errno.
 */
int spisor_spawn(pid_t *child, const char *executable, const posix_spawn_file_actions_t *actions, int is_grouped,
                 char **arguments, char **environment);

/** Adds to actions that the child starts in directory; 0 or the errno. */
int spisor_spawn_in(posix_spawn_file_actions_t *actions, const char *directory);

#endif
