#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "program/running_process.h"

#include "check.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/** An id no system gives a process. */
#define NO_PROCESS 4294967294.0

#if defined(_WIN32)

static double own_id(void) {
    return (double)GetCurrentProcessId();
}

/** A process that ended, whose handle is still open, so its id is not given on. */
static void one_that_ended_does_not_run(void) {
    char command[] = "cmd.exe /d /c exit 0";
    STARTUPINFOA startup = {.cb = sizeof startup};
    PROCESS_INFORMATION child;
    CHECK(CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &startup,
                         &child));
    double id = (double)child.dwProcessId;
    double started = spisor_program_process_start(id);
    CHECK(started > 0 && spisor_program_process_still_runs(id, started));
    ResumeThread(child.hThread);
    WaitForSingleObject(child.hProcess, INFINITE);
    CHECK(!spisor_program_process_still_runs(id, started));
    CHECK(!spisor_program_process_still_runs(id, 0));
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
}

#else

static double own_id(void) {
    return (double)getpid();
}

/** A child that ended and is not reaped, which a signal still reaches. */
static void one_that_ended_does_not_run(void) {
    siginfo_t ended;
    pid_t child = fork();
    if (child == 0) {
        pause();
        _exit(0);
    }
    CHECK(child > 0);
    double started = spisor_program_process_start((double)child);
    CHECK(started > 0 && spisor_program_process_still_runs((double)child, started));
    CHECK(kill(child, SIGKILL) == 0);
    CHECK(waitid(P_PID, (id_t)child, &ended, WEXITED | WNOWAIT) == 0);
    CHECK(kill(child, 0) == 0);
    CHECK(!spisor_program_process_still_runs((double)child, started));
    CHECK(!spisor_program_process_still_runs((double)child, 0));
    CHECK(waitpid(child, NULL, 0) == child);
}

#endif

static void a_process_is_told_by_its_start_from_one_that_got_its_id(void) {
    double started = spisor_program_process_start(own_id());
    CHECK(started > 0);
    CHECK(spisor_program_process_still_runs(own_id(), started));
    CHECK(spisor_program_process_still_runs(own_id(), 0));
    CHECK(!spisor_program_process_still_runs(own_id(), started - 1));
}

static void what_is_no_process_does_not_run(void) {
    CHECK(!spisor_program_process_still_runs(NO_PROCESS, 0));
    CHECK(!spisor_program_process_still_runs(0, 0));
    CHECK(!spisor_program_process_still_runs(-1, 0));
    CHECK(spisor_program_process_start(NO_PROCESS) == 0);
}

int main(void) {
    one_that_ended_does_not_run();
    a_process_is_told_by_its_start_from_one_that_got_its_id();
    what_is_no_process_does_not_run();
    return check_summary("running_process_test");
}
