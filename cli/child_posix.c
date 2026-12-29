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
#include "argument_vector.h"
#include "cli/refusal.h"
#include "cli/terminal_state.h"
#include "monotonic_clock.h"
#include "spawn_posix.h"

extern char **environ;

#define TAKEN_SIGNALS 6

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

/** Whether this process was told to go on since its child was last looked at. */
static volatile sig_atomic_t was_continued = 0;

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

/**
 * @implNote On whichever thread it runs, and never handed to the waiting one as the others are: a SIGCONT that is sent
 * takes back every stop still on its way, a Ctrl+Z pressed since among them.
 */
static void note_continued(int signal_number) {
    (void)signal_number;
    was_continued = 1;
}

/** A signal this process takes while its child runs, and what it does then. */
typedef struct taken_signal {
    int number;
    void (*handler)(int signal_number);
} taken_signal;

/** @implNote SIGCHLD is among them only so that a child's end or stop wakes the wait for it. */
static const taken_signal taken_signals[TAKEN_SIGNALS] = {{SIGINT, hold_on},
                                                          {SIGQUIT, hold_on},
                                                          {SIGHUP, hold_on},
                                                          {SIGTERM, pass_terminate_on},
                                                          {SIGCHLD, wake_the_wait},
                                                          {SIGCONT, note_continued}};

/** Whether signal_number tells of the child or the shell, which this process has to hear of even where it ignored it. */
static int is_heard(int signal_number) {
    return signal_number == SIGCHLD || signal_number == SIGCONT;
}

/**
 * The handlers this process runs while its child does; the ones it had are kept in previous. A signal it was started to
 * ignore, as under nohup, stays so, and the child ignores it as well.
 */
static void take_signals(struct sigaction previous[TAKEN_SIGNALS]) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        struct sigaction action;
        memset(&action, 0, sizeof action);
        action.sa_handler = taken_signals[index].handler;
        sigemptyset(&action.sa_mask);
        sigaction(taken_signals[index].number, NULL, &previous[index]);
        if (is_heard(taken_signals[index].number) || previous[index].sa_handler != SIG_IGN) {
            sigaction(taken_signals[index].number, &action, NULL);
        }
    }
}

static void restore_signals(const struct sigaction previous[TAKEN_SIGNALS]) {
    for (int index = 0; index < TAKEN_SIGNALS; index++) {
        sigaction(taken_signals[index].number, &previous[index], NULL);
    }
}

static int exit_code_of(int status) {
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

static void pause_briefly(void) {
    struct timespec pause = {0, 50 * 1000000L};
    nanosleep(&pause, NULL);
}

/**
 * Looks once whether child ended or stopped, answering as waitpid does, and when neither and waits is set, awaits a
 * signal, a child's end and stop among them though the caller holds that back.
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
    sigaddset(&held, SIGCONT);
    pthread_sigmask(SIG_BLOCK, &held, &before);
    pid_t waited = waitpid(child, status, WNOHANG | WUNTRACED);
    int is_gone = waited > 0 ? !WIFSTOPPED(*status) : waited < 0 && errno != EINTR;
    was_continued = waited == 0 ? 0 : was_continued;
    if (waited == 0 && waits) {
        sigset_t awaited = before;
        sigdelset(&awaited, SIGCHLD);
        sigdelset(&awaited, SIGCONT);
        sigsuspend(&awaited);
    } else if (is_gone) {
        running_child = 0;
    }
    int error = errno;
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    errno = error;
    return waited;
}

/**
 * Stops this process and all else in its group as its child has stopped, so the shell has its prompt, and has the child
 * go on with it.
 *
 * @implNote A child that stopped the whole group stopped this process as well, which then looks at it only after both
 * were told to go on, and may do so before the child does: that stop is over, and is not made a second time. SIGTSTP
 * rather than SIGSTOP, since the system drops it where no shell is there to have the group go on.
 */
static void stop_with(pid_t child) {
    if (!was_continued) {
        kill(0, SIGTSTP);
    }
    if (was_continued) {
        was_continued = 0;
        kill(child, SIGCONT);
    }
}

/** Waits for child, ticking watch every interval while it runs; its exit code, *was_killed 1 when a signal ended it. */
static int wait_for(pid_t child, const cli_child_watch *watch, int *was_killed) {
    int ticking = watch != NULL && watch->tick != NULL;
    double ticked = spisor_monotonic_milliseconds();
    int status = 0;
    for (;;) {
        pid_t waited = reap(child, !ticking, &status);
        if (waited == child && WIFSTOPPED(status)) {
            stop_with(child);
        } else if (waited == child) {
            *was_killed = WIFSIGNALED(status);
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

/** spisor_spawn of executable, its standard input *input when that is not NULL; 0 or the errno. */
static int spawn(pid_t *child, const char *executable, char **list, char **variables, const cli_stream *input) {
    posix_spawn_file_actions_t actions;
    char **environment = variables == NULL ? environ : variables;
    if (input == NULL) {
        return spisor_spawn(child, executable, NULL, 0, list, environment);
    }
    int error = posix_spawn_file_actions_init(&actions);
    if (error != 0) {
        return error;
    }
    error = posix_spawn_file_actions_adddup2(&actions, *input, STDIN_FILENO);
    error = error != 0 ? error : spisor_spawn(child, executable, &actions, 0, list, environment);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

int cli_run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                   const cli_stream *input, const cli_child_watch *watch, int *exit_code, cJSON **refusal) {
    *refusal = NULL;
    char **list = spisor_argument_vector(executable, arguments);
    char **variables = environment == NULL ? NULL : spisor_environment_vector(environment);
    if (list == NULL || (environment != NULL && variables == NULL)) {
        spisor_memory_release(list);
        spisor_free_environment_vector(variables);
        return 0;
    }
    struct sigaction previous[TAKEN_SIGNALS];
    cli_terminal_state *terminal = cli_keep_terminal();
    int was_killed = 0;
    terminate_pending = 0;
    waiting = pthread_self();
    was_continued = 0;
    take_signals(previous);
    pid_t child = 0;
    int error = spawn(&child, executable, list, variables, input);
    spisor_memory_release(list);
    spisor_free_environment_vector(variables);
    int ran = error == 0;
    if (error != 0) {
        *refusal = cli_start_refusal(executable, strerror(error));
    } else {
        running_child = (sig_atomic_t)child;
        if (terminate_pending) {
            terminate_pending = 0;
            kill(child, SIGTERM);
        }
        if (watch != NULL && watch->started != NULL) {
            watch->started((double)child, watch->context);
        }
        *exit_code = wait_for(child, watch, &was_killed);
    }
    if (was_killed) {
        cli_restore_terminal(terminal);
    } else {
        cli_leave_terminal(terminal);
    }
    restore_signals(previous);
    if (terminate_pending) {
        raise(SIGTERM);
    }
    return ran;
}

cJSON *cli_replace_process(const char *executable, const cJSON *arguments, const cli_child_watch *watch) {
    (void)watch;
    char **list = spisor_argument_vector(executable, arguments);
    if (list == NULL) {
        return NULL;
    }
    sigset_t before;
    pthread_sigmask(SIG_SETMASK, spisor_start_signals(), &before);
    execv(executable, list);
    int error = errno;
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    spisor_memory_release(list);
    return cli_start_refusal(executable, strerror(error));
}
