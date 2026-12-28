#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "said_queue.h"

#include "allocation.h"

#define OUT_OF_MEMORY "spisor ran out of memory"

struct runtime_said_entry {
    runtime_said_entry *next;
    char *line;
    char *fix;
    int is_passing;
};

static void free_entry(runtime_said_entry *entry) {
    if (entry != NULL) {
        spisor_memory_release(entry->line);
        spisor_memory_release(entry->fix);
        spisor_memory_release(entry);
    }
}

static runtime_said_entry *new_entry(const char *line, const char *fix, int is_passing) {
    runtime_said_entry *entry = spisor_memory_allocate(sizeof *entry);
    if (entry == NULL) {
        return NULL;
    }
    *entry = (runtime_said_entry){NULL, spisor_memory_duplicate_text(line),
                                  fix == NULL ? NULL : spisor_memory_duplicate_text(fix), is_passing};
    if (entry->line == NULL || (fix != NULL && entry->fix == NULL)) {
        free_entry(entry);
        return NULL;
    }
    return entry;
}

static int is_anything_left(const runtime_said_queue *queue) {
    return queue->first != NULL || queue->has_lost;
}

/** Hands over the entry next in turn, the queue's lock held before and after but not while the caller has it. */
static void say_next(runtime_said_queue *queue) {
    runtime_said_entry *entry = queue->first;
    if (entry == NULL) {
        queue->has_lost = 0;
    } else {
        queue->first = entry->next;
        queue->last = entry->next == NULL ? NULL : queue->last;
    }
    queue->is_saying = 1;
    spisor_mutex_unlock(&queue->lock);
    queue->caller->say(queue->caller->context, entry == NULL ? OUT_OF_MEMORY : entry->line,
                       entry == NULL ? NULL : entry->fix, entry != NULL && entry->is_passing);
    free_entry(entry);
    spisor_mutex_lock(&queue->lock);
    queue->is_saying = 0;
    runtime_condition_wake_all(&queue->changed);
}

static void say_all(void *argument) {
    runtime_said_queue *queue = argument;
    spisor_mutex_lock(&queue->lock);
    while (is_anything_left(queue) || !queue->is_ending) {
        if (is_anything_left(queue)) {
            say_next(queue);
        } else {
            runtime_condition_wait(&queue->changed, &queue->lock);
        }
    }
    spisor_mutex_unlock(&queue->lock);
}

void runtime_open_said(runtime_said_queue *queue, const runtime_caller *caller) {
    *queue = (runtime_said_queue){.caller = caller, .lock = SPISOR_MUTEX_INIT};
    runtime_condition_init(&queue->changed);
    queue->has_thread = runtime_thread_start_beside_signals(&queue->thread, say_all, queue);
}

void runtime_add_said(runtime_said_queue *queue, const char *line, const char *fix, int is_passing) {
    runtime_said_entry *entry = new_entry(line, fix, is_passing);
    spisor_mutex_lock(&queue->lock);
    if (entry == NULL) {
        queue->has_lost = 1;
    } else if (queue->last == NULL) {
        queue->first = entry;
        queue->last = entry;
    } else {
        queue->last->next = entry;
        queue->last = entry;
    }
    runtime_condition_wake_all(&queue->changed);
    spisor_mutex_unlock(&queue->lock);
}

void runtime_drain_said(runtime_said_queue *queue) {
    spisor_mutex_lock(&queue->lock);
    while (is_anything_left(queue) || queue->is_saying) {
        if (queue->has_thread) {
            runtime_condition_wait(&queue->changed, &queue->lock);
        } else {
            say_next(queue);
        }
    }
    spisor_mutex_unlock(&queue->lock);
}

void runtime_close_said(runtime_said_queue *queue) {
    runtime_drain_said(queue);
    if (queue->has_thread) {
        spisor_mutex_lock(&queue->lock);
        queue->is_ending = 1;
        runtime_condition_wake_all(&queue->changed);
        spisor_mutex_unlock(&queue->lock);
        runtime_thread_join(&queue->thread);
        queue->has_thread = 0;
    }
    runtime_condition_destroy(&queue->changed);
}
