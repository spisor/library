#ifndef RUNTIME_PAUSE_H
#define RUNTIME_PAUSE_H

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

/**
 * Sleeps the calling thread for about `milliseconds`, returning at once for a value of zero or less; a signal may
 * end the sleep early on POSIX.
 */
static inline void runtime_pause_milliseconds(long milliseconds) {
    if (milliseconds <= 0) {
        return;
    }
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec pause = {(time_t)(milliseconds / 1000), (milliseconds % 1000) * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

#endif
