#ifndef RUNTIME_THREAD_H
#define RUNTIME_THREAD_H

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "spisor/mutex.h"

#ifdef _WIN32
typedef struct runtime_condition {
    CONDITION_VARIABLE condition;
} runtime_condition;

#define RUNTIME_CONDITION_INIT {CONDITION_VARIABLE_INIT}
#else
typedef struct runtime_condition {
    pthread_cond_t condition;
} runtime_condition;

#define RUNTIME_CONDITION_INIT {PTHREAD_COND_INITIALIZER}
#endif

/** A thread runtime started, joined exactly once with runtime_thread_join. */
typedef struct runtime_thread {
#ifdef _WIN32
    HANDLE handle;
#else
    pthread_t handle;
#endif
    void (*run)(void *argument);
    void *argument;
} runtime_thread;

/** Waits on `condition`, `mutex` held by the caller and held again on return; a wake may be spurious. */
void runtime_condition_wait(runtime_condition *condition, spisor_mutex *mutex);
void runtime_condition_wake_all(runtime_condition *condition);

/**
 * Prepares a condition runtime_condition_wait_for may wait on, timed on a clock no change of the wall clock moves (on
 * macOS, by a relative wait); freed with runtime_condition_destroy. A condition that is never waited on with a time
 * may take RUNTIME_CONDITION_INIT instead.
 */
void runtime_condition_init(runtime_condition *condition);
void runtime_condition_destroy(runtime_condition *condition);

/**
 * As runtime_condition_wait, waiting no longer than `milliseconds`, on a condition runtime_condition_init prepared; it
 * may return early, so a caller checks again.
 *
 * @implNote That a wait on Windows or macOS leaves out the time the machine sleeps, as runtime_clock_milliseconds does,
 * is not proven. One that counts it returns early on waking.
 */
void runtime_condition_wait_for(runtime_condition *condition, spisor_mutex *mutex, double milliseconds);

/**
 * Milliseconds the machine was awake since it started: no change of the wall clock moves it and it stands still while
 * the machine sleeps. Every process of the machine reads the same clock, so one compares what another wrote down.
 */
double runtime_clock_milliseconds(void);

/** Starts `run(argument)` on a new thread `thread` holds, which lives until the join; 0 when none could start. */
int runtime_thread_start(runtime_thread *thread, void (*run)(void *argument), void *argument);

/**
 * As runtime_thread_start, for a thread beside one that waits for signals: it takes none of those sent to the process,
 * which would otherwise end no wait of the other's. On Windows, which sends none, no other than that one.
 *
 * @implNote A process this thread starts would hold every signal back as well, and SIGTERM never end it. So a program
 * is started through "quiet_process.h" or "cli/child.h", which give it what this program was started with, and a host
 * through "process_start.h", which gives it none to hold back, since it outlives the window that starts it.
 */
int runtime_thread_start_beside_signals(runtime_thread *thread, void (*run)(void *argument), void *argument);

/** Waits until the thread's run returned, and frees what the thread held. */
void runtime_thread_join(runtime_thread *thread);

#endif
