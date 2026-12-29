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

static void expect_entry(program_said *said, int index, const char *message, const char *fix, const char *label) {
    cJSON *entries = program_said_entries(said);
    const cJSON *entry = cJSON_GetArrayItem(entries, index);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "message")), message, label);
    const char *shown = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "fix"));
    check_text(shown == NULL ? "none" : shown, fix == NULL ? "none" : fix, label);
    cJSON_Delete(entries);
}

static int count_entries(program_said *said) {
    cJSON *entries = program_said_entries(said);
    int count = cJSON_GetArraySize(entries);
    cJSON_Delete(entries);
    return count;
}

static void say_numbered(program_said *said, int count) {
    for (int index = 1; index <= count; index++) {
        char line[32];
        snprintf(line, sizeof line, "line %d", index);
        program_say_entry(said, line, NULL);
    }
}

/** What was written to standard error since it was led into WRITTEN; freed. */
static char *written(void) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    fflush(stderr);
    return (char *)spisor_read_file_reporting(WRITTEN, &length, &outcome);
}

/** How often part is in what was written, which is then empty. */
static int count_written(const char *part) {
    char *text = written();
    int count = 0;
    for (const char *at = text; at != NULL && (at = strstr(at, part)) != NULL; at++) {
        count++;
    }
    spisor_memory_release(text);
    CHECK(freopen(WRITTEN, "wb", stderr) != NULL);
    return count;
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

static void a_warning_said_again_with_its_fix_is_counted(void) {
    program_said said = started(0);
    program_say_entry(&said, "no key", "sign in");
    int64_t held = spisor_memory_live_blocks();
    for (int second = 1; second < A_DAY_OF_SECONDS; second++) {
        program_say_entry(&said, "no key", "sign in");
    }
    CHECK(spisor_memory_live_blocks() == held);
    CHECK(count_entries(&said) == 1);
    expect_entry(&said, 0, "no key (said 86400 times)", "sign in", "a warning a second for a day");
    CHECK(count_written("no key") == 17);
    program_say_entries_again(&said);
    expect_written("no key (said 86400 times)\nfix: sign in\n", "that day once more");
    program_end_saying(&said);
    expect_written("", "nothing of the count at the end");
}

static void a_second_time_is_seen_though_nothing_was_said_between(void) {
    program_said said = started(0);
    for (int time = 0; time < 5; time++) {
        program_say_entry(&said, "no key", "sign in");
    }
    expect_written("no key\nfix: sign in\nno key (said 2 times)\nfix: sign in\nno key (said 4 times)\nfix: sign in\n",
                   "each doubling, beside the entry");
    program_end_saying(&said);
}

static void what_went_and_came_back_is_told_again(void) {
    program_said said = started(0);
    program_say_entry(&said, "no key", "sign in");
    program_say_entry(&said, "no key", "sign in");
    program_say_entry(&said, "the key is back", NULL);
    program_say_entry(&said, "no key", "sign in");
    expect_written("no key\nfix: sign in\nno key (said 2 times)\nfix: sign in\nthe key is back\nno key\nfix: sign in\n",
                   "it is new after the return");
    CHECK(count_entries(&said) == 3);
    program_end_saying(&said);
}

static void what_is_over_once_read_is_not_said_again(void) {
    program_said said = started(0);
    program_say_entry(&said, "no key", "sign in");
    program_say_passing_entry(&said, "still waiting\x1b[2J", "press Ctrl+C");
    program_say_entry(&said, "no key", "sign in");
    expect_written("no key\nfix: sign in\nstill waiting\\x1b[2J\nfix: press Ctrl+C\n"
                    "no key (said 2 times)\nfix: sign in\n", "one that passes, once");
    CHECK(count_entries(&said) == 1);
    program_say_entries_again(&said);
    expect_written("no key (said 2 times)\nfix: sign in\n", "without the one that passed");
    program_end_saying(&said);
}

static void another_fix_makes_another_entry(void) {
    program_said said = started(0);
    program_say_entry(&said, "no key", NULL);
    program_say_entry(&said, "no key", "sign in");
    program_say_entry(&said, "no key", "buy one");
    expect_written("no key\nno key\nfix: sign in\nno key\nfix: buy one\n", "the same message with other fixes");
    program_end_saying(&said);
}

static void neither_part_breaks_its_line(void) {
    program_said said = started(0);
    program_say_entry(&said, "a\nfix: b", "c\x1b[2J\nd");
    expect_written("a\\x0afix: b\nfix: c\\x1b[2J\\x0ad\n", "a line end within a part");
    program_end_saying(&said);
}

static void only_the_last_entries_are_kept_and_the_rest_counted(void) {
    program_said said = started(0);
    say_numbered(&said, PROGRAM_KEPT_ENTRIES + 3);
    CHECK(count_entries(&said) == PROGRAM_KEPT_ENTRIES);
    expect_entry(&said, 0, "line 4", NULL, "the oldest that is kept");
    CHECK(freopen(WRITTEN, "wb", stderr) != NULL);
    program_say_entries_again(&said);
    char *text = written();
    CHECK(text != NULL && strncmp(text, "(3 earlier messages are not repeated)\nline 4\n", 45) == 0);
    spisor_memory_release(text);
    program_end_saying(&said);
}

static void one_that_registers_keeps_each(void) {
    program_said said = started(1);
    say_numbered(&said, 3 * PROGRAM_KEPT_ENTRIES);
    CHECK(count_entries(&said) == 3 * PROGRAM_KEPT_ENTRIES);
    program_end_saying(&said);
}

static void a_failed_allocation_leaves_nothing(allocation_failure_mode mode) {
    int is_whole = 0;
    int64_t held = spisor_memory_live_blocks();
    for (uint64_t attempt = 1; !is_whole && attempt < 1000; attempt++) {
        program_said said;
        fail_allocation(mode, attempt);
        if (program_start_saying(&said, 0)) {
            program_say_entry(&said, "first", "its fix");
            program_say_entry(&said, "first", "its fix");
            program_say_entry(&said, "second", NULL);
            program_say_entries_again(&said);
            cJSON_Delete(program_said_entries(&said));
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
    a_warning_said_again_with_its_fix_is_counted();
    a_second_time_is_seen_though_nothing_was_said_between();
    what_went_and_came_back_is_told_again();
    what_is_over_once_read_is_not_said_again();
    another_fix_makes_another_entry();
    neither_part_breaks_its_line();
    only_the_last_entries_are_kept_and_the_rest_counted();
    one_that_registers_keeps_each();
    for (allocation_failure_mode mode = FAIL_ONE_ALLOCATION; mode < ALLOCATION_FAILURE_MODES; mode++) {
        a_failed_allocation_leaves_nothing(mode);
    }
    printf("said_lines_test: %d checks failed\n", check_failures);
    return check_failures != 0;
}
