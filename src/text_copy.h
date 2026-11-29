#ifndef SPISOR_TEXT_COPY_H
#define SPISOR_TEXT_COPY_H

#include <string.h>

#include "spisor/allocation.h"

/** A copy of a NUL-terminated text, released with spisor_memory_release; NULL when memory runs out. */
static inline char *spisor_copy_text(const char *text) {
    size_t size = strlen(text) + 1;
    char *copy = spisor_memory_allocate(size);
    if (copy != NULL) {
        memcpy(copy, text, size);
    }
    return copy;
}

#endif
