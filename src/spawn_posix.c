#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif defined(__linux__)
#define _GNU_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "spawn_posix.h"

#include <errno.h>

static sigset_t start_signals;

/** @implNote Before main, since a program may hold signals back in its first line. */
__attribute__((constructor, used)) static void keep_start_signals(void) {
    pthread_sigmask(SIG_SETMASK, NULL, &start_signals);
}

const sigset_t *spisor_start_signals(void) {
    return &start_signals;
}

int spisor_spawn(pid_t *child, const char *executable, const posix_spawn_file_actions_t *actions, int is_grouped,
                 char **arguments, char **environment) {
    posix_spawnattr_t attributes;
    if (posix_spawnattr_init(&attributes) != 0) {
        return ENOMEM;
    }
    int flags = POSIX_SPAWN_SETSIGMASK | (is_grouped ? POSIX_SPAWN_SETPGROUP : 0);
    int error = posix_spawnattr_setflags(&attributes, (short)flags);
    error = error != 0 ? error : posix_spawnattr_setsigmask(&attributes, &start_signals);
    error = error != 0 ? error : posix_spawnattr_setpgroup(&attributes, 0);
    error = error != 0 ? error : posix_spawn(child, executable, actions, &attributes, arguments, environment);
    posix_spawnattr_destroy(&attributes);
    return error;
}

/** @implNote macOS 26 deprecates the name with _np for the one without, which older systems and glibc do not have. */
int spisor_spawn_in(posix_spawn_file_actions_t *actions, const char *directory) {
#if defined(__APPLE__) && __MAC_OS_X_VERSION_MIN_REQUIRED >= 260000
    return posix_spawn_file_actions_addchdir(actions, directory);
#else
    return posix_spawn_file_actions_addchdir_np(actions, directory);
#endif
}
