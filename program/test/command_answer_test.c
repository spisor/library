#include "command_answer.h"

#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "asker.h"
#include "check.h"
#include "spisor/json_allocation.h"

#define COMMAND "orchard list"
#define IN_A_TERMINAL "run `" COMMAND "` in a terminal of its own to see all it says"

typedef cJSON *(*reader)(const cli_quiet_answer *answer, const char *command, cJSON **refusal);

static cli_quiet_answer said(int exit_code, char *output, char *errors) {
    return (cli_quiet_answer){.exit_code = exit_code, .output = output, .errors = errors};
}

static void expect_value(reader read, cli_quiet_answer answer, const char *expected) {
    cJSON *refusal = NULL;
    cJSON *value = read(&answer, COMMAND, &refusal);
    char *text = value == NULL ? NULL : cJSON_PrintUnformatted(value);
    CHECK(refusal == NULL);
    check_text(text == NULL ? "(none)" : text, expected, answer.output);
    cJSON_free(text);
    cJSON_Delete(value);
}

static void expect_told(const cJSON *refusal, const char *message, const char *fix) {
    const char *told = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    const char *way_out = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "fix"));
    check_text(told == NULL ? "(none)" : told, message, "the message");
    check_text(way_out == NULL ? "(none)" : way_out, fix, message);
}

static void expect_refusal(reader read, cli_quiet_answer answer, const char *message, const char *fix) {
    cJSON *refusal = NULL;
    CHECK(read(&answer, COMMAND, &refusal) == NULL);
    expect_told(refusal, message, fix);
    cJSON_Delete(refusal);
}

static void json_is_read_whatever_the_exit_code(void) {
    expect_value(spisor_program_said_json, said(0, "[\n  1\n]\n", "a warning\n"), "[1]");
    expect_value(spisor_program_said_json, said(1, "{\"isRipe\": false}", ""), "{\"isRipe\":false}");
}

static void what_is_no_json_says_why(void) {
    cli_quiet_answer cut = said(0, "[1]", "");
    cut.is_output_cut = 1;
    expect_refusal(spisor_program_said_json, cut, COMMAND " said more than can be read", IN_A_TERMINAL);
    expect_refusal(spisor_program_said_json, said(0, "No plums", ""), COMMAND " did not answer with JSON", IN_A_TERMINAL);
    expect_refusal(spisor_program_said_json, said(1, "", "warming up\n  the well is dry \r\n\n"),
                   COMMAND " failed: the well is dry", IN_A_TERMINAL);
    expect_refusal(spisor_program_said_json, said(3, "", " \n"), COMMAND " ended with 3", IN_A_TERMINAL);
}

static void a_change_says_its_result_last(void) {
    expect_value(spisor_program_said_of_change, said(0, "picking\n{\"isDone\": true}\r\n\n", ""), "{\"isDone\":true}");
    expect_refusal(spisor_program_said_of_change, said(1, "picking\n", "the ladder broke"),
                   COMMAND " failed: the ladder broke", SPISOR_PROGRAM_LOOK_AGAIN);
}

static void memory_that_runs_out_is_no_refusal(allocation_failure_mode mode) {
    cli_quiet_answer answer = said(1, "picking", "the ladder broke");
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        cJSON *refusal = NULL;
        int64_t blocks = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        cJSON *value = spisor_program_said_of_change(&answer, COMMAND, &refusal);
        has_failed = spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(value == NULL && (refusal == NULL) == has_failed);
        cJSON_Delete(refusal);
        CHECK(spisor_memory_live_blocks() == blocks);
    }
}

int main(void) {
    spisor_json_use_library_allocator();
    json_is_read_whatever_the_exit_code();
    what_is_no_json_says_why();
    a_change_says_its_result_last();
    memory_that_runs_out_is_no_refusal(FAIL_ONE_ALLOCATION);
    memory_that_runs_out_is_no_refusal(FAIL_EVERY_LATER_ALLOCATION);
    return check_summary("command_answer_test");
}
