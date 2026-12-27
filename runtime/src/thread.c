#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "thread.h"

#if !defined(_WIN32)
#include <signal.h>
#include <time.h>
#endif

#ifdef _WIN32

void runtime_condition_wait(runtime_condition *condition, spisor_mutex *mutex) {
    SleepConditionVariableSRW(&condition->condition, (PSRWLOCK)&mutex->state, INFINITE, 0);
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

void runtime_condition_wait_for(runtime_condition *condition, spisor_mutex *mutex, double milliseconds) {
    DWORD wait = milliseconds <= 1.0 ? 1 : milliseconds >= 86400000.0 ? 86400000 : (DWORD)milliseconds;
    SleepConditionVariableSRW(&condition->condition, (PSRWLOCK)&mutex->state, wait, 0);
}

double runtime_clock_milliseconds(void) {
    ULONGLONG hundreds_of_nanoseconds = 0;
    QueryUnbiasedInterruptTime(&hundreds_of_nanoseconds);
    return (double)hundreds_of_nanoseconds / 10000.0;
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

int runtime_thread_start_beside_signals(runtime_thread *thread, void (*run)(void *argument), void *argument) {
    return runtime_thread_start(thread, run, argument);
}

void runtime_thread_join(runtime_thread *thread) {
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
}

#else

void runtime_condition_wait(runtime_condition *condition, spisor_mutex *mutex) {
    pthread_cond_wait(&condition->condition, &mutex->state);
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

void runtime_condition_wait_for(runtime_condition *condition, spisor_mutex *mutex, double milliseconds) {
    struct timespec span = span_of(milliseconds);
#if defined(__APPLE__)
    pthread_cond_timedwait_relative_np(&condition->condition, &mutex->state, &span);
#else
    struct timespec until;
    clock_gettime(CLOCK_MONOTONIC, &until);
    until.tv_sec += span.tv_sec;
    until.tv_nsec += span.tv_nsec;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec += 1;
        until.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(&condition->condition, &mutex->state, &until);
#endif
}

/** @implNote CLOCK_MONOTONIC stands still in sleep on Linux but goes on in it on macOS. */
#if defined(__APPLE__)
#define AWAKE_CLOCK CLOCK_UPTIME_RAW
#else
#define AWAKE_CLOCK CLOCK_MONOTONIC
#endif

double runtime_clock_milliseconds(void) {
    struct timespec now;
    clock_gettime(AWAKE_CLOCK, &now);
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

/** @implNote Held back before the thread exists, which then never takes one, and given back to the caller afterwards. */
int runtime_thread_start_beside_signals(runtime_thread *thread, void (*run)(void *argument), void *argument) {
    sigset_t every;
    sigset_t before;
    sigfillset(&every);
    pthread_sigmask(SIG_BLOCK, &every, &before);
    int is_started = runtime_thread_start(thread, run, argument);
    pthread_sigmask(SIG_SETMASK, &before, NULL);
    return is_started;
}

void runtime_thread_join(runtime_thread *thread) {
    pthread_join(thread->handle, NULL);
}

#endif
