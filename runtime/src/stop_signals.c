#if !defined(_WIN32)
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "stop_signals.h"

#include <stddef.h>

#include "atomic.h"

static volatile long heard;

long runtime_stop_signals(void) {
    return heard;
}

void runtime_count_stop_signal(void) {
    runtime_atomic_increment(&heard);
    runtime_end_stop_signal_wait();
}

#if defined(_WIN32)
#include <windows.h>

/** @implNote Never closed, as a handler that still runs once the signals are forgotten sets it. */
static HANDLE wake;

static int has_wake(void) {
    if (wake == NULL) {
        wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    }
    return wake != NULL;
}

void runtime_end_stop_signal_wait(void) {
    SetEvent(wake);
}

void runtime_await_stop_signal(void) {
    WaitForSingleObject(wake, INFINITE);
}

/** @implNote Answers that it handled nothing, so the program's own handler hears the event too. */
static BOOL WINAPI hear(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        runtime_count_stop_signal();
    }
    return FALSE;
}

int runtime_hear_stop_signals(void) {
    heard = 0;
    return has_wake() && SetConsoleCtrlHandler(hear, TRUE);
}

void runtime_forget_stop_signals(void) {
    SetConsoleCtrlHandler(hear, FALSE);
}
#else
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "pause.h"

#define STOP_SIGNALS 2

static const int stop_signals[STOP_SIGNALS] = {SIGTERM, SIGINT};
static struct sigaction before[STOP_SIGNALS];
static int is_taken[STOP_SIGNALS];

/** How often a thread looks for a signal once it can be woken by none. */
#define LOOK_MILLISECONDS 100

/** How long a thread waits for the pipe before it looks, since the program may close it without ending the wait. */
#define WAKE_MILLISECONDS 1000

/** @implNote Never closed, as a handler that still runs once the signals are forgotten writes to it. */
static int wake[2] = {-1, -1};
static struct stat opened[2];
static pid_t owner;

/** 1 while end is still the pipe's, which a program that closes every file it did not open has another file take. */
static int is_wake(int end) {
    struct stat now;
    return wake[end] >= 0 && fstat(wake[end], &now) == 0 && S_ISFIFO(now.st_mode) &&
           now.st_dev == opened[end].st_dev && now.st_ino == opened[end].st_ino;
}

/** @implNote Both ends, as a write to a pipe nobody reads any more ends the process (SIGPIPE). */
static int is_wake_whole(void) {
    return is_wake(0) && is_wake(1);
}

/** @implNote A process forked from the one that made the pipe makes its own, as the two would wake each other. */
static int has_wake(void) {
    if (owner == getpid() && is_wake_whole()) {
        return 1;
    }
    int ends[2];
    if (pipe(ends) != 0) {
        return 0;
    }
    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(ends[1], F_SETFL, O_NONBLOCK) != 0 || fstat(ends[0], &opened[0]) != 0 ||
        fstat(ends[1], &opened[1]) != 0) {
        close(ends[0]);
        close(ends[1]);
        return 0;
    }
    wake[0] = ends[0];
    wake[1] = ends[1];
    owner = getpid();
    return 1;
}

/** @implNote Runs in a signal handler. A full pipe wakes the thread as well, so what the write answers is of no use. */
void runtime_end_stop_signal_wait(void) {
    int error = errno;
    if (is_wake_whole()) {
        ssize_t written = write(wake[1], "", 1);
        (void)written;
    }
    errno = error;
}

/**
 * @implNote A wait for the pipe ends as the program closes it, but not while a child the program forked keeps a copy of
 * its end, so none lasts for ever. Another file may have taken the pipe's place by then, and what that holds is not
 * ours to read.
 */
void runtime_await_stop_signal(void) {
    char woken[64];
    struct pollfd wakes = {wake[0], POLLIN, 0};
    if (is_wake_whole() && poll(&wakes, 1, WAKE_MILLISECONDS) == 0) {
        return;
    }
    if ((wakes.revents & POLLIN) == 0 || !is_wake(0) || read(wake[0], woken, sizeof woken) <= 0) {
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
    }
}

/** A process forked from this one runs this until it is another program, and its signals are no request to this one. */
static void count_own(void) {
    if (getpid() == owner) {
        runtime_count_stop_signal();
    }
}

static void hear(int number, siginfo_t *information, void *context) {
    const struct sigaction *previous = &before[number == stop_signals[0] ? 0 : 1];
    count_own();
    if ((previous->sa_flags & SA_SIGINFO) != 0) {
        previous->sa_sigaction(number, information, context);
    } else {
        previous->sa_handler(number);
    }
}

/** @implNote SA_SIGINFO may stand beside SIG_DFL and SIG_IGN too, so it does not tell whether there is a handler. */
static int asks_the_program(const struct sigaction *action) {
    return action->sa_handler != SIG_DFL && action->sa_handler != SIG_IGN;
}

static int is_ours(const struct sigaction *action) {
    return (action->sa_flags & SA_SIGINFO) != 0 && action->sa_sigaction == hear;
}

/** Keeps this library loaded, as whoever took a signal after it calls its handler for good. */
static void stay_loaded(void) {
    Dl_info self;
    if (dladdr(before, &self) != 0 && self.dli_fname != NULL) {
        (void)dlopen(self.dli_fname, RTLD_NOW | RTLD_NODELETE);
    }
}

/**
 * 1 when now, which stands where hear stood, cannot call it: no handler, or the one that hear itself calls.
 *
 * @implNote A handler meant for one signal alone (SA_RESETHAND) is gone after that one, and hear with it, unless it
 * sets itself again.
 */
static int has_let_go(const struct sigaction *now, const struct sigaction *previous) {
    return !asks_the_program(now) || now->sa_handler == previous->sa_handler;
}

void runtime_forget_stop_signals(void) {
    for (int index = 0; index < STOP_SIGNALS; index++) {
        struct sigaction now;
        if (!is_taken[index] || sigaction(stop_signals[index], NULL, &now) != 0) {
            continue;
        }
        if (is_ours(&now)) {
            is_taken[index] = sigaction(stop_signals[index], &before[index], NULL) != 0;
        } else if (has_let_go(&now, &before[index])) {
            is_taken[index] = 0;
        } else {
            stay_loaded();
        }
    }
}

/** @implNote Forgets first, as a process forked during a run has its signals and may have set its own handler. */
int runtime_hear_stop_signals(void) {
    runtime_forget_stop_signals();
    heard = 0;
    if (!has_wake()) {
        return 0;
    }
    for (int index = 0; index < STOP_SIGNALS; index++) {
        struct sigaction now;
        if (is_taken[index] || sigaction(stop_signals[index], NULL, &now) != 0 || !asks_the_program(&now)) {
            continue;
        }
        before[index] = now;
        now.sa_flags |= SA_SIGINFO;
        now.sa_sigaction = hear;
        is_taken[index] = sigaction(stop_signals[index], &now, NULL) == 0;
    }
    return 1;
}
#endif
