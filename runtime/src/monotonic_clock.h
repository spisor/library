#ifndef RUNTIME_MONOTONIC_CLOCK_H
#define RUNTIME_MONOTONIC_CLOCK_H

#if !defined(_WIN32)
#include <time.h>

/** Milliseconds on CLOCK_MONOTONIC, for measuring a wait: no wall-clock change moves it. */
static inline double runtime_monotonic_milliseconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1000000.0;
}
#endif

#endif
