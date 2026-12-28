#ifndef RUNTIME_RUN_STAMPER_H
#define RUNTIME_RUN_STAMPER_H

#include "thread.h"

/**
 * A thread that has a run record stamped every RUNTIME_DEFAULT_CHECK_MILLISECONDS (run_records.h): `stamp` is called
 * with `context` while `mutex` is held, so whoever changes what it reads holds that too. The rest is the stamper's own.
 */
typedef struct runtime_run_stamper {
    void (*stamp)(void *context);
    void *context;
    spisor_mutex mutex;
    runtime_condition wake;
    double stamped;
    int is_over;
    int is_started;
    runtime_thread thread;
} runtime_run_stamper;

/**
 * Starts the thread for a record that was just written; 0 when the system starts none, and then `mutex` can be held all
 * the same.
 *
 * @implNote A stamp is due by the wall clock, as a sweep judges it by that: it goes on while the machine sleeps, which
 * no timed wait does, so it is looked at often enough to stamp soon after waking. A stamp of a time to come, left by a
 * clock that was set back, is replaced.
 */
int runtime_start_stamping(runtime_run_stamper *stamper, void (*stamp)(void *context), void *context);

/** Ends the thread, after which nothing is stamped any more; nothing when none was started. */
void runtime_end_stamping(runtime_run_stamper *stamper);

#endif
