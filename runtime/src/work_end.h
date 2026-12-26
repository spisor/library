#ifndef RUNTIME_WORK_END_H
#define RUNTIME_WORK_END_H

#include <stddef.h>

/**
 * Whom long work asks, on its own thread and again and again, whether it is still wanted. One given as NULL has nobody
 * end it early.
 */
typedef struct runtime_work_end {
    int (*is_over)(void *context);
    void *context;
} runtime_work_end;

static inline int runtime_is_work_over(const runtime_work_end *end) {
    return end != NULL && end->is_over(end->context);
}

#endif
