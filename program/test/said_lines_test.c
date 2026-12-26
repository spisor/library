#include "said_lines.h"

#include <stdio.h>

#include "allocation_failure.h"
#include "check.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

#define WRITTEN SCRATCH_PATH "/said-lines.txt"
#define A_DAY_OF_SECONDS 86400

static program_said started(int keeps_all) {
    program_said said;
    CHECK(program_start_saying(&said, keeps_all));
    return said;
}

static void expect_line(program_said *said, int index, const char *expected, const char *label) {
    cJSON *lines = program_said_lines(said);
    check_text(cJSON_GetStringValue(cJSON_GetArrayItem(lines, index)), expected, label);
    cJSON_Delete(lines);
}

static int count_lines(program_said *said) {
    cJSON *lines = program_said_lines(said);
    int count = cJSON_GetArraySize(lines);
    cJSON_Delete(lines);
    return count;
}

static void say_numbered(program_said *said, int count) {
    for (int index = 1; index <= count; index++) {
        char line[32];
        snprintf(line, sizeof line, "line %d", index);
        program_say_line(said, line);
    }
}

/** What was written to standard error since it was led into WRITTEN; freed. */
static char *written(void) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    fflush(stderr);
    return (char *)spisor_read_file_reporting(WRITTEN, &length, &outcome);
}

static void expect_written(const char *expected, const char *label) {
    char *text = written();
    if (text == NULL || strcmp(text, expected) != 0) {
        printf("%s: expected \"%s\", got \"%s\"\n", label, expected, text == NULL ? "(null)" : text);
        check_failures++;
    }
    spisor_memory_release(text);
    CHECK(freopen(WRITTEN, "wb", stderr) != NULL);
}

static void a_line_said_again_is_counted_and_not_written(void) {
    program_said said = started(0);
    program_say_line(&said, "first");
    int64_t held = spisor_memory_live_blocks();
    for (int second = 1; second < A_DAY_OF_SECONDS; second++) {
        program_say_line(&said, "first");
    }
    CHECK(spisor_memory_live_blocks() == held);
    expect_line(&said, 0, "first (said 86400 times)", "a warning a second for a day");
    expect_written("first\n", "that day on the terminal");
    program_say_line(&said, "second");
    program_say_line(&said, "first");
    program_say_line(&said, "first");
    expect_written("(the last line was said 86399 times more)\nsecond\nfirst\n", "another line after it");
    program_say_lines_again(&said);
    expect_written("first (said 86400 times)\nsecond\nfirst (said 2 times)\n", "all of it once more");
    program_say_line(&said, "first");
    program_end_saying(&said);
    expect_written("(the last line was said 1 times more)\n", "what was not written yet");
}

static void only_the_last_lines_are_kept_and_the_rest_counted(void) {
    program_said said = started(0);
    say_numbered(&said, PROGRAM_KEPT_LINES + 3);
    CHECK(count_lines(&said) == PROGRAM_KEPT_LINES);
    expect_line(&said, 0, "line 4", "the oldest that is kept");
    CHECK(freopen(WRITTEN, "wb", stderr) != NULL);
    program_say_lines_again(&said);
    char *text = written();
    CHECK(text != NULL && strncmp(text, "(3 earlier lines are not repeated)\nline 4\n", 42) == 0);
    spisor_memory_release(text);
    program_end_saying(&said);
}

static void one_that_registers_keeps_each(void) {
    program_said said = started(1);
    say_numbered(&said, 3 * PROGRAM_KEPT_LINES);
    CHECK(count_lines(&said) == 3 * PROGRAM_KEPT_LINES);
    program_end_saying(&said);
}

static void a_failed_allocation_leaves_nothing(allocation_failure_mode mode) {
    int is_whole = 0;
    int64_t held = spisor_memory_live_blocks();
    for (uint64_t attempt = 1; !is_whole && attempt < 1000; attempt++) {
        program_said said;
        fail_allocation(mode, attempt);
        if (program_start_saying(&said, 0)) {
            program_say_line(&said, "first");
            program_say_line(&said, "first");
            program_say_line(&said, "second");
            program_say_lines_again(&said);
            cJSON_Delete(program_said_lines(&said));
        }
        program_end_saying(&said);
        is_whole = !spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(spisor_memory_live_blocks() == held);
    }
    CHECK(is_whole);
}

int main(void) {
    spisor_json_use_library_allocator();
    CHECK(freopen(WRITTEN, "wb", stderr) != NULL);
    a_line_said_again_is_counted_and_not_written();
    only_the_last_lines_are_kept_and_the_rest_counted();
    one_that_registers_keeps_each();
    for (allocation_failure_mode mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        a_failed_allocation_leaves_nothing(mode);
    }
    printf("said_lines_test: %d checks failed\n", check_failures);
    return check_failures != 0;
}
