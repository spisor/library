#ifndef SPISOR_TEST_ALLOCATION_FAILURE_H
#define SPISOR_TEST_ALLOCATION_FAILURE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "spisor/status.h"

/**
 * How a failure loop arms the allocator. Every loop runs both: one failed allocation finds a failure answered
 * wrongly, and memory staying out finds a failure path, a cleanup or an undo, that itself needs memory.
 */
typedef enum allocation_failure_mode {
    FAIL_ONE_ALLOCATION,
    FAIL_EVERY_LATER_ALLOCATION,
    ALLOCATION_FAILURE_MODES
} allocation_failure_mode;

/** Fails allocation `attempt` as the mode says; 0 disarms in either mode. */
static inline void fail_allocation(allocation_failure_mode mode, uint64_t attempt) {
    if (mode == FAIL_EVERY_LATER_ALLOCATION && attempt != 0) {
        spisor_memory_fail_from(attempt);
    } else {
        spisor_memory_fail_at(attempt);
    }
}

static inline const char *allocation_failure_mode_name(allocation_failure_mode mode) {
    return mode == FAIL_EVERY_LATER_ALLOCATION ? " sticky" : "";
}

/**
 * Which allocations a failure loop fails: from first on each step-th, up to last, or with 0 until a run ends before the
 * allocation came that was to fail (!spisor_memory_failed()), whatever that run answered.
 */
typedef struct failure_points {
    uint64_t first;
    uint64_t step;
    uint64_t last;
} failure_points;

static inline uint64_t failure_part_number(const char *text) {
    char *end = NULL;
    uint64_t number = strtoull(text, &end, 10);
    return text[0] >= '0' && text[0] <= '9' && *end == '\0' ? number : 0;
}

/**
 * The points a test is to fail: with `part <k> <n>` as its last arguments, which *count is then without, each n-th from the
 * k-th on, else every one. The n parts together fail each one, however many there are, and take about equally long.
 * Ends the test as failed when there is no such part.
 */
static inline failure_points failure_points_named(int *count, char **arguments) {
    failure_points points = {1, 1, 0};
    int at = 1;
    while (at < *count && strcmp(arguments[at], "part") != 0) {
        at++;
    }
    if (at >= *count) {
        return points;
    }
    int is_whole = at == *count - 3;
    points.first = is_whole ? failure_part_number(arguments[at + 1]) : 0;
    points.step = is_whole ? failure_part_number(arguments[at + 2]) : 0;
    if (points.first == 0 || points.first > points.step) {
        fprintf(stderr, "part <k> <n> needs k from 1 to n\n");
        exit(EXIT_FAILURE);
    }
    *count = at;
    return points;
}

static inline void in_every_failure_mode(void (*failure_loop)(allocation_failure_mode mode)) {
    for (int mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        failure_loop((allocation_failure_mode)mode);
    }
}

/** Zeroes an answer whole, padding included, and sets its `size`, so empty_unless_answered can read every byte. */
static inline void start_empty(void *answer, size_t bytes) {
    uint32_t size = (uint32_t)bytes;
    memset(answer, 0, bytes);
    memcpy(answer, &size, sizeof size);
}

/** What an operation answers in place of an OUT_OF_MEMORY whose answer was not left empty, which no loop accepts. */
#define NOT_EMPTY_OUT_OF_MEMORY ((spisor_status)98)

/**
 * `status`, or NOT_EMPTY_OUT_OF_MEMORY for an OUT_OF_MEMORY whose answer of `bytes`, begun by start_empty, holds
 * anything past its `size`.
 *
 * @implNote Every byte, not only `storage`: a count left beside storage the call freed sends a caller's read past it.
 */
static inline spisor_status empty_unless_answered(spisor_status status, const void *answer, size_t bytes) {
    const unsigned char *byte = answer;
    if (status != SPISOR_OUT_OF_MEMORY) {
        return status;
    }
    for (size_t index = sizeof(uint32_t); index < bytes; index++) {
        if (byte[index] != 0) {
            fprintf(stderr, "an out-of-memory answer kept byte %zu set\n", index);
            return NOT_EMPTY_OUT_OF_MEMORY;
        }
    }
    return status;
}

#endif
