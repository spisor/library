#ifndef SPISOR_MUTEX_H
#define SPISOR_MUTEX_H

/**
 * @file
 * A lock between the threads of one process, not reentrant, which spisor/lock.h's lock between processes is not. One
 * starts unheld from SPISOR_MUTEX_INIT, whether static or copied into memory the caller allocated, and needs no end.
 */

#ifdef _WIN32
/** @implNote One pointer wide, as an SRWLOCK is, so this header needs none of the platform's. */
typedef struct spisor_mutex {
    void *state;
} spisor_mutex;

#define SPISOR_MUTEX_INIT {0}
#else
#include <pthread.h>

typedef struct spisor_mutex {
    pthread_mutex_t state;
} spisor_mutex;

#define SPISOR_MUTEX_INIT {PTHREAD_MUTEX_INITIALIZER}
#endif

void spisor_mutex_lock(spisor_mutex *mutex);
void spisor_mutex_unlock(spisor_mutex *mutex);

#endif
