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
}

#if defined(_WIN32)
#include <windows.h>

/** @implNote Answers that it handled nothing, so the program's own handler hears the event too. */
static BOOL WINAPI hear(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        runtime_count_stop_signal();
    }
    return FALSE;
}

void runtime_hear_stop_signals(void) {
    heard = 0;
    SetConsoleCtrlHandler(hear, TRUE);
}

void runtime_forget_stop_signals(void) {
    SetConsoleCtrlHandler(hear, FALSE);
}
#else
#include <dlfcn.h>
#include <signal.h>

#define STOP_SIGNALS 2

static const int stop_signals[STOP_SIGNALS] = {SIGTERM, SIGINT};
static struct sigaction before[STOP_SIGNALS];
static int is_taken[STOP_SIGNALS];

static void hear(int number, siginfo_t *information, void *context) {
    const struct sigaction *previous = &before[number == stop_signals[0] ? 0 : 1];
    runtime_count_stop_signal();
    if ((previous->sa_flags & SA_SIGINFO) != 0) {
        previous->sa_sigaction(number, information, context);
    } else {
        previous->sa_handler(number);
    }
}

static int asks_the_program(const struct sigaction *action) {
    return (action->sa_flags & SA_SIGINFO) != 0 || (action->sa_handler != SIG_DFL && action->sa_handler != SIG_IGN);
}

static int is_ours(const struct sigaction *action) {
    return (action->sa_flags & SA_SIGINFO) != 0 && action->sa_sigaction == hear;
}

void runtime_hear_stop_signals(void) {
    heard = 0;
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
}

/** Keeps this library loaded, as whoever took a signal after it calls its handler for good. */
static void stay_loaded(void) {
    Dl_info self;
    if (dladdr(before, &self) != 0 && self.dli_fname != NULL) {
        (void)dlopen(self.dli_fname, RTLD_NOW | RTLD_NODELETE);
    }
}

void runtime_forget_stop_signals(void) {
    for (int index = 0; index < STOP_SIGNALS; index++) {
        struct sigaction now;
        if (!is_taken[index] || sigaction(stop_signals[index], NULL, &now) != 0) {
            continue;
        }
        if (is_ours(&now)) {
            is_taken[index] = sigaction(stop_signals[index], &before[index], NULL) != 0;
        } else {
            stay_loaded();
        }
    }
}
#endif
