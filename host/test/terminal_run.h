#ifndef HOST_TEST_TERMINAL_RUN_H
#define HOST_TEST_TERMINAL_RUN_H

#include "host_fixture.h"

#include "host_output.h"
#include "pause.h"
#include "spisor/allocation.h"

#if !defined(_WIN32)
#include <poll.h>
#endif

/** @file spisor-host run in a terminal, as a person runs it. A test including it defines _XOPEN_SOURCE as 700 first. */

#if defined(_WIN32)
/** The exit code of an interface that crashed with an access violation, past what a signed 32-bit code holds. */
#define TERMINAL_EXIT_CODE "3221225477"
#define TERMINAL_EXIT_VALUE 0xC0000005u

/**
 * spisor-host as a person types it in a terminal with the NULL-ended arguments, the terminal forced on through the test build's hook, since a
 * Windows test cannot give a child a console it reads as attached; its exit code, *pid 0 since it never runs as the
 * interface.
 */
static inline int run_in_a_terminal(host_world *world, program *run, const char *const *arguments, long *pid) {
    world->terminal_attached = 1;
    *pid = 0;
    return world_run(world, run, arguments, NULL);
}

#else
#define TERMINAL_EXIT_CODE "42"
#define TERMINAL_EXIT_VALUE 42u

/** The world's environment as execve takes one, NULL-ended, freed with free_variables. */
static inline char **variables_of(const host_world *world) {
    cJSON *environment = world_environment(world);
    size_t count = (size_t)cJSON_GetArraySize(environment);
    char **variables = spisor_memory_allocate_zeroed(count + 1, sizeof *variables);
    size_t index = 0;
    for (const cJSON *entry = environment->child; entry != NULL; entry = entry->next) {
        variables[index] = spisor_memory_allocate(strlen(entry->string) + strlen(entry->valuestring) + 2);
        sprintf(variables[index++], "%s=%s", entry->string, entry->valuestring);
    }
    cJSON_Delete(environment);
    return variables;
}

static inline void free_variables(char **variables) {
    for (size_t index = 0; variables[index] != NULL; index++) {
        spisor_memory_release(variables[index]);
    }
    spisor_memory_release(variables);
}

/** Reads what the terminal holds and drops it, so spisor-host never blocks writing to it; 0 once it has hung up. */
static inline int drain_terminal(int controller) {
    struct pollfd waiting = {controller, POLLIN, 0};
    char buffer[512];
    if (poll(&waiting, 1, 10) <= 0) {
        return 1;
    }
    return read(controller, buffer, sizeof buffer) > 0;
}

static inline int status_code(int status) {
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

/**
 * Runs spisor-host with the NULL-ended arguments in a session of its own whose controlling terminal is a new pseudo-terminal, its standard input
 * and, when shows_output, its output that terminal, and the rest the run's files; its exit code, -1 when it did not end in time, *pid
 * the process it ran as.
 */
static inline int run_in_a_session(host_world *world, program *run, const char *const *arguments, long *pid,
                                   int shows_output) {
    char *words[8] = {(char *)SPISOR_HOST_PATH};
    size_t count = 1;
    for (; *arguments != NULL && count < 7; arguments++) {
        words[count++] = (char *)*arguments;
    }
    char label[32];
    snprintf(label, sizeof label, "run-%d", ++world->runs);
    prepare_program(run, world->streams, label);
    int controller = posix_openpt(O_RDWR | O_NOCTTY);
    const char *name = controller >= 0 && grantpt(controller) == 0 && unlockpt(controller) == 0 ? ptsname(controller)
                                                                                                : NULL;
    CHECK(name != NULL);
    char **variables = variables_of(world);
    pid_t child = name == NULL ? -1 : fork();
    if (child == 0) {
        setsid();
        int terminal = open(name, O_RDWR);
        int error = open(run->err_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        dup2(terminal, 0);
        dup2(shows_output ? terminal : open(run->out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600), 1);
        dup2(error, 2);
        if (chdir(world->base.root) != 0) {
            _exit(126);
        }
        execve(SPISOR_HOST_PATH, words, variables);
        _exit(127);
    }
    free_variables(variables);
    *pid = (long)child;
    int code = -1;
    int listening = 1;
    double started = runtime_now_milliseconds();
    while (child > 0 && code < 0 && runtime_now_milliseconds() - started < 120000) {
        if (listening) {
            listening = drain_terminal(controller);
        } else {
            runtime_pause_milliseconds(10);
        }
        int status = 0;
        if (waitpid(child, &status, WNOHANG) == child) {
            code = status_code(status);
            tell_ended_by_signal(&(ended_program){(long)child, started, world->base.state, status});
        }
    }
    if (child > 0 && code < 0) {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
    }
    if (controller >= 0) {
        close(controller);
    }
    run->out = shows_output ? copy_text("") : read_text_file(run->out_path);
    run->err = read_text_file(run->err_path);
    return code;
}

/** run_in_a_session with its output shown. */
static inline int run_in_a_terminal(host_world *world, program *run, const char *const *arguments, long *pid) {
    return run_in_a_session(world, run, arguments, pid, 1);
}
#endif

#endif
