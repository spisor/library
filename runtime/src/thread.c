#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "thread.h"

#if !defined(_WIN32)
#include <time.h>
#endif

#ifdef _WIN32

void runtime_mutex_lock(runtime_mutex *mutex) {
    AcquireSRWLockExclusive(&mutex->lock);
}

void runtime_mutex_unlock(runtime_mutex *mutex) {
    ReleaseSRWLockExclusive(&mutex->lock);
}

void runtime_condition_wait(runtime_condition *condition, runtime_mutex *mutex) {
    SleepConditionVariableSRW(&condition->condition, &mutex->lock, INFINITE, 0);
}

void runtime_condition_wake_all(runtime_condition *condition) {
    WakeAllConditionVariable(&condition->condition);
}

void runtime_condition_init(runtime_condition *condition) {
    InitializeConditionVariable(&condition->condition);
}

void runtime_condition_destroy(runtime_condition *condition) {
    (void)condition;
}

void runtime_condition_wait_for(runtime_condition *condition, runtime_mutex *mutex, double milliseconds) {
    DWORD wait = milliseconds <= 1.0 ? 1 : milliseconds >= 86400000.0 ? 86400000 : (DWORD)milliseconds;
    SleepConditionVariableSRW(&condition->condition, &mutex->lock, wait, 0);
}

double runtime_clock_milliseconds(void) {
    return (double)GetTickCount64();
}

static DWORD WINAPI run_thread(LPVOID started) {
    runtime_thread *thread = started;
    thread->run(thread->argument);
    return 0;
}

int runtime_thread_start(runtime_thread *thread, void (*run)(void *argument), void *argument) {
    thread->run = run;
    thread->argument = argument;
    thread->handle = CreateThread(NULL, 0, run_thread, thread, 0, NULL);
    return thread->handle != NULL;
}

void runtime_thread_join(runtime_thread *thread) {
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
}

#else

void runtime_mutex_lock(runtime_mutex *mutex) {
    pthread_mutex_lock(&mutex->lock);
}

void runtime_mutex_unlock(runtime_mutex *mutex) {
    pthread_mutex_unlock(&mutex->lock);
}

void runtime_condition_wait(runtime_condition *condition, runtime_mutex *mutex) {
    pthread_cond_wait(&condition->condition, &mutex->lock);
}

void runtime_condition_wake_all(runtime_condition *condition) {
    pthread_cond_broadcast(&condition->condition);
}

/** @implNote macOS has no clock attribute for a condition, so there its timed waits are relative instead. */
void runtime_condition_init(runtime_condition *condition) {
#if defined(__APPLE__)
    pthread_cond_init(&condition->condition, NULL);
#else
    pthread_condattr_t attributes;
    pthread_condattr_init(&attributes);
    pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
    pthread_cond_init(&condition->condition, &attributes);
    pthread_condattr_destroy(&attributes);
#endif
}

void runtime_condition_destroy(runtime_condition *condition) {
    pthread_cond_destroy(&condition->condition);
}

static struct timespec span_of(double milliseconds) {
    struct timespec span;
    long long nanoseconds = (long long)((milliseconds < 1.0 ? 1.0 : milliseconds) * 1000000.0);
    span.tv_sec = (time_t)(nanoseconds / 1000000000LL);
    span.tv_nsec = (long)(nanoseconds % 1000000000LL);
    return span;
}

void runtime_condition_wait_for(runtime_condition *condition, runtime_mutex *mutex, double milliseconds) {
    struct timespec span = span_of(milliseconds);
#if defined(__APPLE__)
    pthread_cond_timedwait_relative_np(&condition->condition, &mutex->lock, &span);
#else
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += span.tv_sec;
    until.tv_nsec += span.tv_nsec;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec += 1;
        until.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&condition->condition, &mutex->lock, &until);
#endif
}

double runtime_clock_milliseconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1000000.0;
}

static void *run_thread(void *started) {
    runtime_thread *thread = started;
    thread->run(thread->argument);
    return NULL;
}

int runtime_thread_start(runtime_thread *thread, void (*run)(void *argument), void *argument) {
    thread->run = run;
    thread->argument = argument;
    return pthread_create(&thread->handle, NULL, run_thread, thread) == 0;
}

void runtime_thread_join(runtime_thread *thread) {
    pthread_join(thread->handle, NULL);
}

#endif
