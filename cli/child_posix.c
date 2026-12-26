#include "who_ends.h"
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cli/child.h"
#include "allocation.h"
#include "cli/refusal.h"
#include "monotonic_clock.h"

extern char **environ;

#define TAKEN_SIGNALS 4

static volatile sig_atomic_t running_child = 0;
static volatile sig_atomic_t terminate_pending = 0;
/** The thread that waits for the child, set before any handler here can run. */
static pthread_t waiting;

/**
 * Whether the handler that asks runs on the waiting thread, which is handed the signal otherwise.
 *
 * @implNote The system gives a signal to any thread that takes it, and while the waiting one looks at the child it
 * holds them back. A child's end kept by another thread would wake nobody, and the wait would last for ever; a SIGTERM
 * passed on by another one could be lost while the child starts, or go to whoever has the child's id by then.
 */
static int is_on_waiting_thread(int signal_number) {
    int is_on_it = pthread_equal(pthread_self(), waiting);
    if (!is_on_it) {
        pthread_kill(waiting, signal_number);
    }
    return is_on_it;
}

static void pass_terminate_on(int signal_number) {
    if (!is_on_waiting_thread(signal_number)) {
        return;
    }
    if (running_child > 0) {
        kill((pid_t)running_child, SIGTERM);
    } else {
        terminate_pending = 1;
    }
}

static void wake_the_wait(int signal_number) {
    (void)is_on_waiting_thread(signal_number);
}

static void hold_on(int signal_number) {
    (void)signal_number;
}

/** @implNote SIGCHLD is among them only so that a child's end wakes the wait for it. */
static const int taken_signals[TAKEN_SIGNALS] = {SIGINT, SIGHUP, SIGTERM, SIGCHLD};

static void (*handler_of(int signal_number))(int) {
    return signal_number == SIGTERM ? pass_terminate_on : signal_number == SIGCHLD ? wake_the_wait : hold_on;
}

/** The handlers this process runs while its child does; the ones it had are kept in previous. */
static void take_signals(struct sigaction previous[TAKEN_SIGNALS]) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        struct sigaction action;
        memset(&action, 0, sizeof action);
        action.sa_handler = handler_of(taken_signals[index]);
        sigemptyset(&action.sa_mask);
        sigaction(taken_signals[index], &action, &previous[index]);
    }
}

static void restore_signals(const struct sigaction previous[TAKEN_SIGNALS]) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        sigaction(taken_signals[index], &previous[index], NULL);
    }
}

static char **argument_list(const char *executable, const cJSON *arguments) {
    char **list = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(arguments) + 2, sizeof *list);
    size_t index = 0;
    if (list != NULL) {
        list[index++] = (char *)executable;
    }
    for (const cJSON *argument = list == NULL || arguments == NULL ? NULL : arguments->child; argument != NULL;
         argument = argument->next) {
        list[index++] = argument->valuestring;
    }
    return list;
}

static void free_environment_list(char **list) {
    for (char **entry = list; entry != NULL && *entry != NULL; entry++) {
        spisor_memory_release(*entry);
    }
    spisor_memory_release(list);
}

static char **environment_list(const cJSON *environment) {
    char **list = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(environment) + 1, sizeof *list);
    size_t index = 0;
    for (const cJSON *entry = list == NULL ? NULL : environment->child; entry != NULL; entry = entry->next) {
        if (!cJSON_IsString(entry)) {
            continue;
        }
        char *line = spisor_memory_allocate(strlen(entry->string) + strlen(entry->valuestring) + 2);
        if (line == NULL) {
            free_environment_list(list);
            return NULL;
        }
        strcpy(line, entry->string);
        strcat(line, "=");
        strcat(line, entry->valuestring);
        list[index++] = line;
    }
    return list;
}

static int exit_code_of(int status) {
#if defined(__APPLE__)
    if (WIFSIGNALED(status)) {
        who_note("child of cli ended", 0, WTERMSIG(status), __FILE__, __LINE__, status);
    }
#endif
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

static void pause_briefly(void) {
    struct timespec pause = {0, 50 * 1000000L};
    nanosleep(&pause, NULL);
}

/**
 * Looks once whether child ended, answering as waitpid does, and when it has not and waits is set, awaits a signal, a
 * child's end among them though the caller holds that back.
 *
 * @implNote Once reaped, child's id is any process's, so a SIGTERM is passed on to it only while it is not: held back
 * from before the look until running_child is cleared.
 */
static pid_t reap(pid_t child, int waits, int *status) {
    sigset_t held;
    sigset_t before;
    sigemptyset(&held);
    sigaddset(&held, SIGTERM);
    sigaddset(&held, SIGCHLD);
    pthread_sigmask(SIG_BLOCK, &held, &before);
    pid_t waited = waitpid(child, status, WNOHANG);
    if (waited == 0 && waits) {
        sigset_t awaited = before;
        sigdelset(&awaited, SIGCHLD);
        sigsuspend(&awaited);
    } else if (waited != 0 && (waited > 0 || errno != EINTR)) {
        running_child = 0;
    }
    int error = errno;
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    errno = error;
    return waited;
}

/** Waits for child, ticking watch every interval while it runs; its exit code. */
static int wait_for(pid_t child, const cli_child_watch *watch) {
    int ticking = watch != NULL && watch->tick != NULL;
    double ticked = spisor_monotonic_milliseconds();
    int status = 0;
    for (;;) {
        pid_t waited = reap(child, !ticking, &status);
        if (waited == child) {
            return exit_code_of(status);
        }
        if (waited < 0 && errno != EINTR) {
            return 1;
        }
        if (ticking && spisor_monotonic_milliseconds() - ticked >= watch->interval_milliseconds) {
            watch->tick(watch->context);
            ticked = spisor_monotonic_milliseconds();
        }
        if (ticking) {
            pause_briefly();
        }
    }
}

/** posix_spawn of executable, its standard input *input when that is not NULL; 0 or the errno. */
static int spawn(pid_t *child, const char *executable, char **list, char **variables, const cli_stream *input) {
    posix_spawn_file_actions_t actions;
    char **environment = variables == NULL ? environ : variables;
    if (input == NULL) {
        return posix_spawn(child, executable, NULL, NULL, list, environment);
    }
    int error = posix_spawn_file_actions_init(&actions);
    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_adddup2(&actions, *input, STDIN_FILENO);
    error = error != 0 ? error : posix_spawn(child, executable, &actions, NULL, list, environment);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

int cli_run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                   const cli_stream *input, const cli_child_watch *watch, int *exit_code, cJSON **refusal) {
    *refusal = NULL;
    char **list = argument_list(executable, arguments);
    char **variables = environment == NULL ? NULL : environment_list(environment);
    if (list == NULL || (environment != NULL && variables == NULL)) {
        spisor_memory_release(list);
        free_environment_list(variables);
        return 0;
    }
    struct sigaction previous[TAKEN_SIGNALS];
    terminate_pending = 0;
    waiting = pthread_self();
    take_signals(previous);
    pid_t child = 0;
    int error = spawn(&child, executable, list, variables, input);
    spisor_memory_release(list);
    free_environment_list(variables);
    int ran = error == 0;
    if (error != 0) {
        *refusal = cli_start_refusal(executable, strerror(error));
    } else {
        running_child = (sig_atomic_t)child;
        if (terminate_pending) {
            kill(child, SIGTERM);
        }
        if (watch != NULL && watch->started != NULL) {
            watch->started((double)child, watch->context);
        }
        *exit_code = wait_for(child, watch);
    }
    restore_signals(previous);
    return ran;
}

cJSON *cli_replace_process(const char *executable, const cJSON *arguments, const cli_child_watch *watch) {
    (void)watch;
    char **list = argument_list(executable, arguments);
    if (list == NULL) {
        return NULL;
    }
    execv(executable, list);
    int error = errno;
    spisor_memory_release(list);
    return cli_start_refusal(executable, strerror(error));
}
