#ifndef SPISOR_TEST_FAILURE_PARTS_H
#define SPISOR_TEST_FAILURE_PARTS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"

/**
 * How many allocations fewer than the clean run another run of the same case may make: a time it writes has a digit more
 * or fewer, and a buffer then grows once more or once less.
 */
#define ALLOCATION_DRIFT 3

/**
 * Whether a failure loop ends after the run that was to fail allocation `attempt`, which it does when none failed in it.
 * That is right only past the `allocations` of a clean run, less ALLOCATION_DRIFT: a run that ends before left the rest
 * to be failed by nobody, which is a failed check. One that makes a few fewer is said.
 */
static inline int ends_failure_loop(const char *label, uint64_t attempt, uint64_t allocations, int failed) {
    if (!failed && attempt + ALLOCATION_DRIFT <= allocations) {
        fprintf(stderr, "%s: nothing failed at allocation %llu, though a clean run makes %llu\n", label,
                (unsigned long long)attempt, (unsigned long long)allocations);
        check_failures++;
    } else if (!failed && attempt <= allocations) {
        printf("%s: the last run makes at least %llu allocations fewer than the clean run's %llu\n", label,
               (unsigned long long)(allocations - attempt + 1), (unsigned long long)allocations);
    }
    return !failed;
}

/** The part of a test that one process runs, number of count, or the whole test when number is 0. */
typedef struct failure_part {
    uint64_t number;
    uint64_t count;
} failure_part;

static inline uint64_t failure_part_number(const char *text) {
    char *end = NULL;
    uint64_t number = strtoull(text, &end, 10);
    return text[0] >= '0' && text[0] <= '9' && *end == '\0' ? number : 0;
}

/**
 * The part `part <k> <n>` names as the last arguments, which *argument_count is then without; the whole test without
 * them. Ends the test as failed when there is no such part or n is not `count`, the parts the source splits it into.
 */
static inline failure_part failure_part_named(int *argument_count, char **arguments, uint64_t count) {
    failure_part part = {0, count};
    int at = 1;
    while (at < *argument_count && strcmp(arguments[at], "part") != 0) {
        at++;
    }
    if (at >= *argument_count) {
        return part;
    }
    int is_whole = at == *argument_count - 3;
    part.number = is_whole ? failure_part_number(arguments[at + 1]) : 0;
    if (part.number == 0 || part.number > count || failure_part_number(arguments[at + 2]) != count) {
        fprintf(stderr, "part <k> <n> needs k from 1 to n, and n to be %llu\n", (unsigned long long)count);
        exit(EXIT_FAILURE);
    }
    *argument_count = at;
    return part;
}

/**
 * Whether `part` runs the loop, one case in one mode, whose source gives it to the part `assigned`.
 *
 * @implNote A loop is never shared out by allocation number: two processes may count the same run differently, so a
 * number is another allocation in each, and some would be failed by nobody.
 */
static inline int runs_in_part(failure_part part, uint64_t assigned) {
    return part.number == 0 || part.number == assigned;
}

/**
 * Notes that a loop, `label` in the mode of the name `mode`, is given to `assigned` in `taken`, one flag a part; a
 * failed check when there is no such part.
 */
static inline void take_failure_part(const char *label, const char *mode, uint64_t assigned, int *taken, uint64_t count) {
    if (assigned == 0 || assigned > count) {
        fprintf(stderr, "%s%s: is in no part from 1 to %llu\n", label, mode, (unsigned long long)count);
        check_failures++;
        return;
    }
    taken[assigned - 1] = 1;
}

/** How many allocations two neighbouring ranges of one loop both fail. */
#define FAILURE_RANGE_OVERLAP 32

/**
 * How far a process's clean run may be from the count in the source: two processes, one that far above and one that far
 * below, are then still no further apart than their ranges overlap.
 */
#define FAILURE_RANGE_TOLERANCE (FAILURE_RANGE_OVERLAP / 2)

/** The allocations one part of a single large loop fails, first to last, or until a run ends whole when last is 0. */
typedef struct failure_range {
    uint64_t first;
    uint64_t last;
} failure_range;

/** The range of `part` in a loop too large for one part, whose clean run makes about `expected` allocations. */
static inline failure_range failure_range_of(failure_part part, uint64_t expected) {
    failure_range range = {1, 0};
    uint64_t width = expected / part.count;
    if (part.number > 1) {
        uint64_t before = (part.number - 1) * width;
        range.first = before > FAILURE_RANGE_OVERLAP ? before - FAILURE_RANGE_OVERLAP + 1 : 1;
    }
    if (part.number != 0 && part.number < part.count) {
        range.last = part.number * width;
    }
    return range;
}

/** Counts a failed check when a clean run's `allocations` are too far from `expected` for the ranges to meet. */
static inline void check_failure_ranges_meet(const char *label, uint64_t allocations, uint64_t expected) {
    uint64_t apart = allocations > expected ? allocations - expected : expected - allocations;
    if (apart > FAILURE_RANGE_TOLERANCE) {
        fprintf(stderr, "%s: a clean run makes %llu allocations, its ranges are laid out for %llu\n", label,
                (unsigned long long)allocations, (unsigned long long)expected);
        check_failures++;
    }
}

#endif
