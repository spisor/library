#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <string.h>

#include "check.h"
#include "pause.h"
#include "said_queue.h"
#include "spisor/allocation.h"

/**
 * @file
 * What a session says reaches its caller in order and on a thread of its own, so a caller that does not return, as one
 * that writes to a terminal nobody reads does, holds up nobody who says something and no wait that asks for a stop.
 */

/** Long enough for a thread that could go on to have done so. */
#define MOMENT_MILLISECONDS 200

/** What was heard, each entry followed by a line end, while the gate, shut, keeps the caller in the first of them. */
typedef struct listener {
    spisor_mutex lock;
    runtime_condition changed;
    int is_shut;
    int is_inside;
    char heard[256];
} listener;

static void open_gate(listener *told) {
    spisor_mutex_lock(&told->lock);
    told->is_shut = 0;
    runtime_condition_wake_all(&told->changed);
    spisor_mutex_unlock(&told->lock);
}

static void hear(void *context, const char *line, const char *fix, int is_passing) {
    listener *told = context;
    spisor_mutex_lock(&told->lock);
    told->is_inside = 1;
    runtime_condition_wake_all(&told->changed);
    while (told->is_shut) {
        runtime_condition_wait(&told->changed, &told->lock);
    }
    strcat(told->heard, line);
    strcat(told->heard, fix == NULL ? "" : "|");
    strcat(told->heard, fix == NULL ? "" : fix);
    strcat(told->heard, is_passing ? " (passing)\n" : "\n");
    spisor_mutex_unlock(&told->lock);
}

static int never_stop(void *context, runtime_wait wait) {
    (void)context;
    (void)wait;
    return 0;
}

static listener new_listener(int is_shut) {
    return (listener){.lock = SPISOR_MUTEX_INIT, .changed = RUNTIME_CONDITION_INIT, .is_shut = is_shut};
}

static void await_inside(listener *told) {
    spisor_mutex_lock(&told->lock);
    while (!told->is_inside) {
        runtime_condition_wait(&told->changed, &told->lock);
    }
    spisor_mutex_unlock(&told->lock);
}

static void open_gate_later(void *argument) {
    runtime_pause_milliseconds(MOMENT_MILLISECONDS);
    open_gate(argument);
}

static void a_caller_that_does_not_return_holds_up_nobody_who_says_something(void) {
    listener told = new_listener(1);
    runtime_caller caller = {&told, hear, never_stop};
    runtime_said_queue queue;
    runtime_thread opener;
    runtime_open_said(&queue, &caller);
    runtime_add_said(&queue, "one", NULL, 0);
    await_inside(&told);
    runtime_add_said(&queue, "two", "do it", 0);
    runtime_add_said(&queue, "three", NULL, 1);
    check_text(told.heard, "", "while the caller is in the first");
    CHECK(runtime_thread_start(&opener, open_gate_later, &told));
    runtime_drain_said(&queue);
    check_text(told.heard, "one\ntwo|do it\nthree (passing)\n", "once a drain returned");
    runtime_thread_join(&opener);
    runtime_close_said(&queue);
}

static void closing_hands_over_what_was_said_last(void) {
    listener told = new_listener(0);
    runtime_caller caller = {&told, hear, never_stop};
    runtime_said_queue queue;
    runtime_open_said(&queue, &caller);
    runtime_add_said(&queue, "last", NULL, 0);
    runtime_close_said(&queue);
    check_text(told.heard, "last\n", "what was said before the close");
}

/** @implNote As where the system starts no thread: what is said then waits for the one that opened the session. */
static void without_a_thread_a_drain_hands_over_itself(void) {
    listener told = new_listener(0);
    runtime_caller caller = {&told, hear, never_stop};
    runtime_said_queue queue;
    runtime_open_said(&queue, &caller);
    runtime_close_said(&queue);
    runtime_condition_init(&queue.changed);
    runtime_add_said(&queue, "one", NULL, 0);
    runtime_add_said(&queue, "two", NULL, 0);
    check_text(told.heard, "", "before the drain");
    runtime_drain_said(&queue);
    check_text(told.heard, "one\ntwo\n", "after the drain");
    runtime_condition_destroy(&queue.changed);
}

int main(void) {
    a_caller_that_does_not_return_holds_up_nobody_who_says_something();
    closing_hands_over_what_was_said_last();
    without_a_thread_a_drain_hands_over_itself();
    return check_summary("said_queue_test");
}
