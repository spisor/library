/**
 * @file
 * A child the system reaped by itself, as it does for a program that ignores its children's ends: its id may be any
 * process's by then, so a run that cannot wait for it signals nobody. Every signal this program sends is counted here
 * instead of sent.
 */

#if defined(__linux__)
#define _POSIX_C_SOURCE 200809L
#endif

#include <signal.h>
#include <stdio.h>

#include "allocation.h"
#include "check.h"
#include "process_run.h"

static int signals_sent = 0;

int kill(pid_t pid, int signal_number) {
    (void)pid;
    (void)signal_number;
    signals_sent++;
    return 0;
}

int main(void) {
    char *problem = NULL;
    int exit_code = 0;
    signal(SIGCHLD, SIG_IGN);
    CHECK(!runtime_run_to_exit("/bin/sh", NULL, 5000, NULL, &exit_code, NULL, &problem));
    CHECK(problem != NULL);
    CHECK(signals_sent == 0);
    spisor_memory_release(problem);
    return check_summary("reaped_child_test");
}
