#include "spisor/mutex.h"

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

_Static_assert(sizeof(SRWLOCK) == sizeof(void *), "spisor_mutex holds an SRWLOCK in its one pointer");

void spisor_mutex_lock(spisor_mutex *mutex) {
    AcquireSRWLockExclusive((PSRWLOCK)&mutex->state);
}

void spisor_mutex_unlock(spisor_mutex *mutex) {
    ReleaseSRWLockExclusive((PSRWLOCK)&mutex->state);
}

#else

void spisor_mutex_lock(spisor_mutex *mutex) {
    pthread_mutex_lock(&mutex->state);
}

void spisor_mutex_unlock(spisor_mutex *mutex) {
    pthread_mutex_unlock(&mutex->state);
}

#endif
