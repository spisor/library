#ifndef RUNTIME_THREAD_H
#define RUNTIME_THREAD_H

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#ifdef _WIN32
typedef struct runtime_mutex {
    SRWLOCK lock;
} runtime_mutex;

typedef struct runtime_condition {
    CONDITION_VARIABLE condition;
} runtime_condition;

#define RUNTIME_MUTEX_INIT {SRWLOCK_INIT}
#define RUNTIME_CONDITION_INIT {CONDITION_VARIABLE_INIT}
#else
typedef struct runtime_mutex {
    pthread_mutex_t lock;
} runtime_mutex;

typedef struct runtime_condition {
    pthread_cond_t condition;
} runtime_condition;

#define RUNTIME_MUTEX_INIT {PTHREAD_MUTEX_INITIALIZER}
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

void runtime_mutex_lock(runtime_mutex *mutex);
void runtime_mutex_unlock(runtime_mutex *mutex);

/** Waits on `condition`, `mutex` held by the caller and held again on return; a wake may be spurious. */
void runtime_condition_wait(runtime_condition *condition, runtime_mutex *mutex);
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
 */
void runtime_condition_wait_for(runtime_condition *condition, runtime_mutex *mutex, double milliseconds);

/** Milliseconds on a clock no change of the wall clock moves, for measuring how long a wait has left. */
double runtime_clock_milliseconds(void);

/** Starts `run(argument)` on a new thread `thread` holds, which lives until the join; 0 when none could start. */
int runtime_thread_start(runtime_thread *thread, void (*run)(void *argument), void *argument);

/** Waits until the thread's run returned, and frees what the thread held. */
void runtime_thread_join(runtime_thread *thread);

#endif
