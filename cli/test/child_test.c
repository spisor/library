#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "cli/child.h"
#include "cli/quiet_run.h"

/** Far past what a child that ends at once takes, on any machine. */
#define LONGEST_WAIT_SECONDS 60
#define SECONDS_FOR_A_LOST_SIGNAL 10
#define HOLDS_BACK "holds-back"

static int ends_after_a_look = 0;
static atomic_int is_collected = 0;
static atomic_int signals_after_collection = 0;
static int waits_for_collection = 0;
static int loses_signals = 0;
static int lost_signals = 0;

static void pause_briefly(void) {
    struct timespec moment = {0, 10 * 1000000L};
    nanosleep(&moment, NULL);
}

/** Gives the thread that is to take the signal of a child's end the time for it, which this one holds back. */
static void await_taking(void) {
    sigset_t pending;
    int is_pending = 1;
    for (int turn = 0; is_pending && turn < 50; turn++) {
        pause_briefly();
        sigpending(&pending);
        is_pending = sigismember(&pending, SIGCHLD);
    }
}

/**
 * Stands in for the system's waitpid: a child found running ends before the look at it returns, so its SIGCHLD comes in
 * the gap between that look and the wait for a signal.
 */
pid_t waitpid(pid_t child, int *status, int options) {
    siginfo_t ended;
    pid_t waited = wait4(child, status, options, NULL);
    if (waited == 0 && ends_after_a_look) {
        while (waitid(P_PID, (id_t)child, &ended, WEXITED | WNOWAIT) != 0) {
        }
        await_taking();
    }
    if (waited == child) {
        is_collected = 1;
    }
    return waited;
}

/** The system's own kill. @implNote macOS calls syscall deprecated and offers nothing in its place. */
static int send_signal(pid_t process, int signal_number) {
#if defined(__APPLE__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    return syscall(SYS_kill, process, signal_number, 1);
#pragma clang diagnostic pop
#else
    return (int)syscall(SYS_kill, process, signal_number);
#endif
}

/**
 * Stands in for the system's kill: a signal waits until the child was collected, where another thread can do that, and
 * goes nowhere then; every signal is lost while loses_signals is set.
 */
int kill(pid_t process, int signal_number) {
    if (loses_signals) {
        lost_signals++;
        return 0;
    }
    for (int turn = 0; waits_for_collection && !is_collected && turn < 100; turn++) {
        pause_briefly();
    }
    signals_after_collection += is_collected;
    return waits_for_collection && is_collected ? 0 : send_signal(process, signal_number);
}

static void say_the_wait_never_ended(int signal_number) {
    static const char message[] = "the wait for a child never ended\n";
    (void)signal_number;
    (void)!write(STDERR_FILENO, message, sizeof message - 1);
    _exit(1);
}

static int run_child(const char *script, const cli_child_watch *watch) {
    cJSON *arguments = cJSON_CreateArray();
    cJSON *refusal = NULL;
    int exit_code = -1;
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-c"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(script));
    CHECK(cli_run_child("/bin/sh", arguments, NULL, NULL, watch, &exit_code, &refusal));
    CHECK(refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
    return exit_code;
}

static int run_ending_child(void) {
    return run_child("sleep 0.2; exit 7", NULL);
}

static void *stand_by(void *told) {
    char byte;
    while (read(*(int *)told, &byte, 1) < 0) {
    }
    return NULL;
}

/** The system gives the signal of a child's end to any thread that takes it, while the waiting one holds it back. */
static void a_child_s_end_is_seen_though_another_thread_takes_its_signal(void) {
    pthread_t other;
    int told[2];
    CHECK(pipe(told) == 0);
    CHECK(pthread_create(&other, NULL, stand_by, &told[0]) == 0);
    ends_after_a_look = 1;
    CHECK(run_ending_child() == 7);
    ends_after_a_look = 0;
    close(told[1]);
    pthread_join(other, NULL);
    close(told[0]);
}

static void terminate_through(double pid, void *other) {
    (void)pid;
    CHECK(pthread_kill(*(pthread_t *)other, SIGTERM) == 0);
}

/** Its id may be anybody's by then. The child ends by itself meanwhile, or by the signal that is passed on in time. */
static void a_terminate_another_thread_takes_never_goes_to_a_collected_child(void) {
    pthread_t other;
    int told[2];
    cli_child_watch watch = {terminate_through, NULL, 0, &other};
    CHECK(pipe(told) == 0);
    CHECK(pthread_create(&other, NULL, stand_by, &told[0]) == 0);
    is_collected = 0;
    signals_after_collection = 0;
    waits_for_collection = 1;
    int exit_code = run_child("exec sleep 0.3", &watch);
    CHECK(exit_code == 0 || exit_code == 128 + SIGTERM);
    close(told[1]);
    pthread_join(other, NULL);
    waits_for_collection = 0;
    CHECK(signals_after_collection == 0);
    close(told[0]);
}

static void a_terminate_another_thread_takes_reaches_the_child(void) {
    pthread_t other;
    int told[2];
    cli_child_watch watch = {terminate_through, NULL, 0, &other};
    CHECK(pipe(told) == 0);
    CHECK(pthread_create(&other, NULL, stand_by, &told[0]) == 0);
    is_collected = 0;
    CHECK(run_child("exec sleep 30", &watch) == 128 + SIGTERM);
    close(told[1]);
    pthread_join(other, NULL);
    close(told[0]);
}

static void a_child_s_end_is_seen_though_its_caller_holds_the_signal_back(void) {
    sigset_t held;
    sigset_t before;
    sigset_t after;
    sigemptyset(&held);
    sigaddset(&held, SIGCHLD);
    pthread_sigmask(SIG_BLOCK, &held, &before);
    CHECK(run_ending_child() == 7);
    pthread_sigmask(SIG_SETMASK, &before, &after);
    CHECK(sigismember(&after, SIGCHLD) == 1);
}

/** The exit code of script, run by cli_run_quietly. */
static int run_quietly(const char *script) {
    cJSON *arguments = cJSON_CreateArray();
    cJSON *refusal = NULL;
    cli_quiet_answer answer;
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-c"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString(script));
    cli_quiet_run run = {
        .executable = "/bin/sh", .arguments = arguments, .timeout_milliseconds = 10000, .most_bytes = 100};
    CHECK(cli_run_quietly(&run, &answer, &refusal));
    int exit_code = answer.exit_code;
    cli_free_quiet_answer(&answer);
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
    return exit_code;
}

/** A sandbox can refuse a signal as well, and what is told to end by one must not be waited for without a limit. */
static void a_quiet_run_ends_though_its_signals_are_lost(void) {
    unsigned left = alarm(SECONDS_FOR_A_LOST_SIGNAL);
    lost_signals = 0;
    loses_signals = 1;
    CHECK(run_quietly("exit 3") == 3);
    loses_signals = 0;
    CHECK(lost_signals > 0);
    alarm(left);
}

/** The signal that ended script, run in the place of a process that holds back what this thread does; 0 for none. */
static int run_in_place(const char *script) {
    int status = 0;
    pid_t child = fork();
    if (child == 0) {
        cJSON *arguments = cJSON_CreateArray();
        cJSON_AddItemToArray(arguments, cJSON_CreateString("-c"));
        cJSON_AddItemToArray(arguments, cJSON_CreateString(script));
        cJSON_Delete(cli_replace_process("/bin/sh", arguments, NULL));
        _exit(127);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child);
    return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

/** From a thread that takes no signal, as runtime_thread_start_beside_signals starts one. */
static void a_child_of_a_thread_that_takes_no_signal_ends_on_a_terminate(void) {
    static const char *const ENDS_ITSELF = "kill -TERM $$; exit 3";
    sigset_t every;
    sigset_t before;
    sigfillset(&every);
    sigdelset(&every, SIGALRM);
    pthread_sigmask(SIG_BLOCK, &every, &before);
    CHECK(run_child(ENDS_ITSELF, NULL) == 128 + SIGTERM);
    CHECK(run_quietly(ENDS_ITSELF) == 128 + SIGTERM);
    CHECK(run_in_place(ENDS_ITSELF) == SIGTERM);
    pthread_sigmask(SIG_SETMASK, &before, NULL);
}

/** In this test, started again by a process that holds SIGUSR1 back, which an exec leaves held back. */
static void a_child_holds_back_what_its_program_was_started_to_hold_back(void) {
    static const char *const SIGNALS_ITSELF = "kill -USR1 $$; exit 3";
    sigset_t none;
    sigemptyset(&none);
    pthread_sigmask(SIG_SETMASK, &none, NULL);
    CHECK(run_child(SIGNALS_ITSELF, NULL) == 3);
    CHECK(run_quietly(SIGNALS_ITSELF) == 3);
}

static void start_holding_back(const char *program) {
    int status = 0;
    pid_t child = fork();
    if (child == 0) {
        sigset_t held;
        sigemptyset(&held);
        sigaddset(&held, SIGUSR1);
        pthread_sigmask(SIG_BLOCK, &held, NULL);
        execl(program, program, HOLDS_BACK, (char *)NULL);
        _exit(127);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void quit_this_program(double pid, void *unused) {
    (void)pid, (void)unused;
    CHECK(raise(SIGQUIT) == 0);
}

/** As with Ctrl+\\, which the terminal sends to both, while the child takes it for a key of its own. */
static void a_quit_the_child_takes_does_not_end_this_program(void) {
    const cli_child_watch watch = {quit_this_program, NULL, 0, NULL};
    CHECK(run_child("trap '' QUIT; sleep 0.2; exit 7", &watch) == 7);
}

/** nohup ignores a closed terminal for all that is started under it. */
static void a_child_ignores_what_this_program_was_started_to_ignore(void) {
    static const int NUMBERS[] = {SIGHUP, SIGINT, SIGQUIT, SIGTERM};
    for (size_t index = 0; index < sizeof NUMBERS / sizeof *NUMBERS; index++) {
        char script[64];
        snprintf(script, sizeof script, "kill -%d $$; exit 3", NUMBERS[index]);
        CHECK(run_child(script, NULL) == 128 + NUMBERS[index]);
        signal(NUMBERS[index], SIG_IGN);
        CHECK(run_child(script, NULL) == 3);
        CHECK(signal(NUMBERS[index], SIG_DFL) == SIG_IGN);
    }
}

static int is_asked(const char *only, const char *name) {
    return only == NULL || strcmp(only, name) == 0;
}

int main(int count, char **arguments) {
    const char *only = count > 1 ? arguments[1] : NULL;
    signal(SIGALRM, say_the_wait_never_ended);
    alarm(LONGEST_WAIT_SECONDS);
    if (only != NULL && strcmp(only, HOLDS_BACK) == 0) {
        a_child_holds_back_what_its_program_was_started_to_hold_back();
        return check_summary("cli_child_test, holding back");
    }
    if (is_asked(only, "mask")) {
        a_child_of_a_thread_that_takes_no_signal_ends_on_a_terminate();
        start_holding_back(arguments[0]);
    }
    if (is_asked(only, "lost")) {
        a_quiet_run_ends_though_its_signals_are_lost();
    }
    if (is_asked(only, "taken")) {
        a_child_s_end_is_seen_though_another_thread_takes_its_signal();
    }
    if (is_asked(only, "held")) {
        a_child_s_end_is_seen_though_its_caller_holds_the_signal_back();
    }
    if (is_asked(only, "collected")) {
        a_terminate_another_thread_takes_never_goes_to_a_collected_child();
    }
    if (is_asked(only, "terminate")) {
        a_terminate_another_thread_takes_reaches_the_child();
    }
    if (is_asked(only, "quit")) {
        a_quit_the_child_takes_does_not_end_this_program();
    }
    if (is_asked(only, "ignored")) {
        a_child_ignores_what_this_program_was_started_to_ignore();
    }
    return check_summary("cli_child_test");
}
