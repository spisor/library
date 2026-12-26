#include <stdint.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"

/** Longer than what a text has room for at first, so joining it allocates more than once. */
#define LONG_PART "a part that is longer than the room a text has at first, which is sixty-four bytes"

static void check_joined(const char *const *parts, size_t count, const char *expected, const char *label) {
    char *text = spisor_joined_text(parts, count);
    check_text(text, expected, label);
    spisor_memory_release(text);
}

static void parts_are_joined_in_order(void) {
    const char *parts[] = {"first ", "", "second ", LONG_PART};
    check_joined(parts, 4, "first second " LONG_PART, "four parts");
    check_joined(parts, 1, "first ", "one part");
    check_joined(parts, 0, "", "no part");
}

static void a_failed_allocation_answers_nothing_and_leaves_nothing(allocation_failure_mode mode) {
    const char *parts[] = {"first ", LONG_PART};
    int is_whole = 0;
    for (uint64_t attempt = 1; !is_whole && attempt < 100; attempt++) {
        fail_allocation(mode, attempt);
        char *text = spisor_joined_text(parts, 2);
        is_whole = !spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(is_whole == (text != NULL));
        spisor_memory_release(text);
        CHECK(spisor_memory_live_blocks() == 0);
    }
    CHECK(is_whole);
}

int main(void) {
    parts_are_joined_in_order();
    for (allocation_failure_mode mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        a_failed_allocation_answers_nothing_and_leaves_nothing(mode);
    }
    return check_summary("joined_text_test");
}
