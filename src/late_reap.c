#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "late_reap.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <sys/wait.h>
#include <time.h>

#include "monotonic_clock.h"

#define FIRST_PAUSE_NANOSECONDS 50000L
#define LONGEST_PAUSE_NANOSECONDS 2000000L

static void *reap_late(void *child) {
    while (waitpid((pid_t)(intptr_t)child, NULL, 0) < 0 && errno == EINTR) {
    }
    return NULL;
}

static void stay_loaded(void) {
#if defined(RTLD_NODELETE)
    Dl_info own;
    if (dladdr((void *)(uintptr_t)reap_late, &own) != 0 && own.dli_fname != NULL) {
        (void)dlopen(own.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    }
#endif
}

/** @implNote The thread takes no signal, which are the program's. */
static void hand_over(pid_t child) {
    pthread_t thread;
    sigset_t all;
    sigset_t before;
    stay_loaded();
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &before);
    if (pthread_create(&thread, NULL, reap_late, (void *)(intptr_t)child) == 0) {
        pthread_detach(thread);
    }
    pthread_sigmask(SIG_SETMASK, &before, NULL);
}

int spisor_reap_by(pid_t pid, double until) {
    struct timespec pause = {0, FIRST_PAUSE_NANOSECONDS};
    pid_t reaped;
    while ((reaped = waitpid(pid, NULL, WNOHANG)) == 0 || (reaped < 0 && errno == EINTR)) {
        if (spisor_monotonic_milliseconds() >= until) {
            hand_over(pid);
            return 0;
        }
        nanosleep(&pause, NULL);
        pause.tv_nsec = pause.tv_nsec * 2 < LONGEST_PAUSE_NANOSECONDS ? pause.tv_nsec * 2 : LONGEST_PAUSE_NANOSECONDS;
    }
    return 1;
}
