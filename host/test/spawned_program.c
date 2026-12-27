#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _GNU_SOURCE
#endif

#include "spawned_program.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>

#define OUTPUT_FLAGS (O_WRONLY | O_CREAT | O_TRUNC)
#define OUTPUT_MODE 0600

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
/** @implNote The name without _np is new in macOS 26 and glibc has none, so the old one is used on every system. */
static int add_directory(posix_spawn_file_actions_t *actions, const char *directory) {
    return posix_spawn_file_actions_addchdir_np(actions, directory);
}
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

static int add_actions(posix_spawn_file_actions_t *actions, const spawned_program *program) {
    int error = posix_spawn_file_actions_addopen(actions, 0, program->input, O_RDONLY, 0);
    error = error != 0 ? error : posix_spawn_file_actions_addopen(actions, 1, program->output, OUTPUT_FLAGS, OUTPUT_MODE);
    error = error != 0 ? error : posix_spawn_file_actions_addopen(actions, 2, program->error, OUTPUT_FLAGS, OUTPUT_MODE);
    return error != 0 ? error : add_directory(actions, program->directory);
}

static int spawn_with(pid_t *pid, const spawned_program *program, posix_spawn_file_actions_t *actions) {
    posix_spawnattr_t attributes;
    int error = add_actions(actions, program);
    if (error != 0 || (error = posix_spawnattr_init(&attributes)) != 0) {
        return error;
    }
    error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
    error = error != 0 ? error : posix_spawn(pid, program->arguments[0], actions, &attributes, program->arguments,
                                            program->variables);
    posix_spawnattr_destroy(&attributes);
    return error;
}

long spawn_program(const spawned_program *program) {
    posix_spawn_file_actions_t actions;
    pid_t pid = 0;
    int error = posix_spawn_file_actions_init(&actions);
    if (error == 0) {
        error = spawn_with(&pid, program, &actions);
        posix_spawn_file_actions_destroy(&actions);
    }
    errno = error;
    return error == 0 ? (long)pid : 0;
}
