#ifndef RUNTIME_PAGES_RUN_H
#define RUNTIME_PAGES_RUN_H

#include "cJSON.h"
#include "runtime/pages.h"

/** Slow work of a page, on a thread of its own. */
typedef struct runtime_pages_run runtime_pages_run;

/** What a run came to: what its work answered, or `refusal`, or neither when memory ran out. */
typedef struct runtime_pages_ended {
    cJSON *answer;
    cJSON *refusal;
} runtime_pages_ended;

/**
 * What a run does, with `context`. `perform` answers as runtime_pages_ended says. `stop` has it end early and may be called
 * from any thread, before it began too; NULL for work that is short or has to end by itself. `release` frees the context.
 */
typedef struct runtime_pages_work {
    void *context;
    cJSON *(*perform)(void *context, cJSON **refusal);
    void (*stop)(void *context);
    void (*release)(void *context);
} runtime_pages_work;

/** Starts work, which it takes over; its end is told with the writer's `changed`. NULL when memory or threads run out. */
runtime_pages_run *runtime_pages_run_start(const terminal_writer *writer, const runtime_pages_work *work);

/** Has the work end early where it can; the run still has to be ended. */
void runtime_pages_run_stop(runtime_pages_run *run);

/** Whether the work ended, so that runtime_pages_run_end does not wait. */
int runtime_pages_run_is_over(runtime_pages_run *run);

/** Waits for the end, hands over what it came to, NULL to drop it, and frees the run. */
void runtime_pages_run_end(runtime_pages_run *run, runtime_pages_ended *ended);

#endif
