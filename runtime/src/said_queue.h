#ifndef RUNTIME_SAID_QUEUE_H
#define RUNTIME_SAID_QUEUE_H

#include "session_caller.h"
#include "thread.h"

/**
 * @file
 * What a session says to its caller, handed over in order by a thread that holds no lock. A caller may take as
 * long as it likes, as one that writes to a terminal nobody reads does, and a session says some of it while it holds
 * the lock that every other launch of the loader waits for.
 */

typedef struct runtime_said_entry runtime_said_entry;

/** The queue of one session, which stays where it is from its opening to its closing. */
typedef struct runtime_said_queue {
    const runtime_caller *caller;
    spisor_mutex lock;
    runtime_condition changed;
    runtime_said_entry *first;
    runtime_said_entry *last;
    int has_lost;
    int is_saying;
    int is_ending;
    int has_thread;
    runtime_thread thread;
} runtime_said_queue;

/** Begins the queue to caller, which is borrowed; without a thread what is said waits for runtime_drain_said. */
void runtime_open_said(runtime_said_queue *queue, const runtime_caller *caller);

/** Adds an entry, copied, and returns at once; one there is no memory for is replaced by one that says so. */
void runtime_add_said(runtime_said_queue *queue, const char *line, const char *fix, int is_passing);

/** Waits until the caller took everything added before; called with no lock held. */
void runtime_drain_said(runtime_said_queue *queue);

/** Drains the queue and ends its thread. */
void runtime_close_said(runtime_said_queue *queue);

#endif
