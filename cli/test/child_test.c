#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"
#include "cli/child.h"

/** Far past what a child that ends at once takes, on any machine. */
#define LONGEST_WAIT_SECONDS 60

static int ends_after_a_look = 0;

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
    }
    return waited;
}

static void say_nobody_woke_the_wait(int signal_number) {
    static const char message[] = "nobody woke the wait for a child that ended\n";
    (void)signal_number;
    (void)!write(STDERR_FILENO, message, sizeof message - 1);
    _exit(1);
}

static int run_ending_child(void) {
    cJSON *arguments = cJSON_CreateArray();
    cJSON *refusal = NULL;
    int exit_code = -1;
    cJSON_AddItemToArray(arguments, cJSON_CreateString("-c"));
    cJSON_AddItemToArray(arguments, cJSON_CreateString("sleep 0.2; exit 7"));
    CHECK(cli_run_child("/bin/sh", arguments, NULL, NULL, NULL, &exit_code, &refusal));
    CHECK(refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
    return exit_code;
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

int main(int count, char **arguments) {
    const char *only = count > 1 ? arguments[1] : "";
    signal(SIGALRM, say_nobody_woke_the_wait);
    alarm(LONGEST_WAIT_SECONDS);
    if (strcmp(only, "held") != 0) {
        a_child_s_end_is_seen_though_another_thread_takes_its_signal();
    }
    if (strcmp(only, "taken") != 0) {
        a_child_s_end_is_seen_though_its_caller_holds_the_signal_back();
    }
    return check_summary("cli_child_test");
}
