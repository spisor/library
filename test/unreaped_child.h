#ifndef TEST_UNREAPED_CHILD_H
#define TEST_UNREAPED_CHILD_H

/** @file A child of this process that has ended and was not waited for, which a signal 0 still finds. */

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"

static pid_t end_unreaped_child(void) {
    siginfo_t ended;
    pid_t child = fork();
    if (child == 0) {
        _exit(0);
    }
    CHECK(child > 0 && waitid(P_PID, (id_t)child, &ended, WEXITED | WNOWAIT) == 0);
    CHECK(kill(child, 0) == 0);
    return child;
}

static void reap_child(pid_t child) {
    CHECK(waitpid(child, NULL, 0) == child);
}

#endif
