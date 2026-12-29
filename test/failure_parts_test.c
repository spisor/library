#include <stdint.h>

#include "check.h"
#include "failure_parts.h"

#define LOOP_ALLOCATIONS 1000
#define RANGES 4

/** The checks that failed since `before`, which are then forgotten: the test wanted them to. */
static int wanted_failures(int before) {
    int failures = check_failures - before;
    check_failures = before;
    return failures;
}

static void a_loop_ends_only_past_what_a_clean_run_makes(void) {
    int before = check_failures;
    int ended = ends_failure_loop("invented", 5, 5, 1) || ends_failure_loop("invented", 6, 5, 1);
    int ended_past = ends_failure_loop("invented", 6, 5, 0);
    int failures = wanted_failures(before);
    CHECK(!ended && ended_past && failures == 0);
    int ended_early = ends_failure_loop("invented", 5, 5 + ALLOCATION_DRIFT, 0);
    failures = wanted_failures(before);
    CHECK(ended_early && failures == 1);
}

static void a_run_may_make_a_few_allocations_less_than_the_clean_one(void) {
    int before = check_failures;
    int ended = ends_failure_loop("invented", 5, 5, 0) && ends_failure_loop("invented", 5, 4 + ALLOCATION_DRIFT, 0);
    int failures = wanted_failures(before);
    CHECK(ended && failures == 0);
}

static void the_last_arguments_name_a_part(void) {
    char program[] = "test";
    char word[] = "native";
    char named[] = "part";
    char number[] = "2";
    char count[] = "3";
    char *arguments[] = {program, word, named, number, count, NULL};
    int argument_count = 5;
    failure_part part = failure_part_named(&argument_count, arguments, 3);
    CHECK(part.number == 2 && part.count == 3 && argument_count == 2);
    CHECK(!runs_in_part(part, 1) && runs_in_part(part, 2) && !runs_in_part(part, 3));
    part = failure_part_named(&argument_count, arguments, 3);
    CHECK(part.number == 0 && part.count == 3 && argument_count == 2);
    CHECK(runs_in_part(part, 1) && runs_in_part(part, 2) && runs_in_part(part, 3));
}

static void a_loop_in_no_part_is_a_failed_check(void) {
    int taken[2] = {0};
    int before = check_failures;
    take_failure_part("invented", "", 0, taken, 2);
    take_failure_part("invented", " sticky", 3, taken, 2);
    int failures = wanted_failures(before);
    CHECK(failures == 2 && !taken[0] && !taken[1]);
    take_failure_part("invented", "", 2, taken, 2);
    CHECK(!taken[0] && taken[1]);
}

/** Whether `part` fails allocation `number` of the source's count in a process that makes `extra` more before it. */
static int range_holds(uint64_t part, int64_t extra, int64_t number) {
    failure_range range = failure_range_of((failure_part){part, RANGES}, LOOP_ALLOCATIONS);
    int64_t here = number + extra;
    return here >= (int64_t)range.first && (range.last == 0 || here <= (int64_t)range.last);
}

/** Whether no allocation is left out when the odd parts count `odd` more than the source says and the others `even`. */
static int ranges_hold_every_allocation(int64_t odd, int64_t even) {
    for (int64_t number = 1; number <= LOOP_ALLOCATIONS; number++) {
        int held = 0;
        for (uint64_t part = 1; part <= RANGES; part++) {
            held = held || range_holds(part, part % 2 == 1 ? odd : even, number);
        }
        if (!held) {
            return 0;
        }
    }
    return 1;
}

static void ranges_meet_however_far_two_processes_may_count_apart(void) {
    CHECK(ranges_hold_every_allocation(0, 0));
    CHECK(ranges_hold_every_allocation(FAILURE_RANGE_TOLERANCE, 0));
    CHECK(ranges_hold_every_allocation(0, FAILURE_RANGE_OVERLAP));
    CHECK(ranges_hold_every_allocation(FAILURE_RANGE_OVERLAP, 0));
    CHECK(!ranges_hold_every_allocation(FAILURE_RANGE_OVERLAP + 1, 0));
}

static void the_last_range_and_the_whole_test_are_open_ended(void) {
    failure_range whole = failure_range_of((failure_part){0, RANGES}, LOOP_ALLOCATIONS);
    failure_range first = failure_range_of((failure_part){1, RANGES}, LOOP_ALLOCATIONS);
    failure_range last = failure_range_of((failure_part){RANGES, RANGES}, LOOP_ALLOCATIONS);
    CHECK(whole.first == 1 && whole.last == 0);
    CHECK(first.first == 1 && first.last == 250);
    CHECK(last.first == 750 - FAILURE_RANGE_OVERLAP + 1 && last.last == 0);
}

static void a_count_too_far_from_the_source_is_a_failed_check(void) {
    int before = check_failures;
    check_failure_ranges_meet("invented", LOOP_ALLOCATIONS + FAILURE_RANGE_TOLERANCE, LOOP_ALLOCATIONS);
    check_failure_ranges_meet("invented", LOOP_ALLOCATIONS - FAILURE_RANGE_TOLERANCE, LOOP_ALLOCATIONS);
    CHECK(wanted_failures(before) == 0);
    check_failure_ranges_meet("invented", LOOP_ALLOCATIONS + FAILURE_RANGE_TOLERANCE + 1, LOOP_ALLOCATIONS);
    check_failure_ranges_meet("invented", LOOP_ALLOCATIONS - FAILURE_RANGE_TOLERANCE - 1, LOOP_ALLOCATIONS);
    int failures = wanted_failures(before);
    CHECK(failures == 2);
}

int main(void) {
    a_loop_ends_only_past_what_a_clean_run_makes();
    a_run_may_make_a_few_allocations_less_than_the_clean_one();
    the_last_arguments_name_a_part();
    a_loop_in_no_part_is_a_failed_check();
    ranges_meet_however_far_two_processes_may_count_apart();
    the_last_range_and_the_whole_test_are_open_ended();
    a_count_too_far_from_the_source_is_a_failed_check();
    return check_summary("failure_parts_test");
}
