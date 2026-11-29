#ifndef RUNTIME_PAUSE_H
#define RUNTIME_PAUSE_H

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

/** Sleeps the calling thread for about `milliseconds`; a signal may end the sleep early on POSIX. */
static inline void runtime_pause_milliseconds(unsigned long milliseconds) {
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec pause = {(time_t)(milliseconds / 1000), (long)(milliseconds % 1000) * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

#endif
