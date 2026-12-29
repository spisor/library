#include "command_answer.h"

#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "check.h"
#include "spisor/json_allocation.h"

#define COMMAND "orchard list"
#define IN_A_TERMINAL "run `" COMMAND "` in a terminal of its own to see all it says"

static cli_quiet_answer said(int exit_code, char *output, char *errors) {
    return (cli_quiet_answer){.exit_code = exit_code, .output = output, .errors = errors};
}

static void expect_value(cli_quiet_answer answer, const char *expected) {
    cJSON *refusal = NULL;
    cJSON *value = spisor_program_said_json(&answer, COMMAND, &refusal);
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

static void expect_refusal(cli_quiet_answer answer, const char *message, const char *fix) {
    cJSON *refusal = NULL;
    CHECK(spisor_program_said_json(&answer, COMMAND, &refusal) == NULL);
    expect_told(refusal, message, fix);
    cJSON_Delete(refusal);
}

static void json_is_read_whatever_the_exit_code(void) {
    expect_value(said(0, "[\n  1\n]\n", "a warning\n"), "[1]");
    expect_value(said(1, "{\"isRipe\": false}", ""), "{\"isRipe\":false}");
    expect_value(said(0, "\xEF\xBB\xBF[1]", ""), "[1]");
}

static void what_is_no_json_says_why(void) {
    cli_quiet_answer cut = said(0, "[1]", "");
    cut.is_output_cut = 1;
    expect_refusal(cut, COMMAND " said more than can be read", IN_A_TERMINAL);
    expect_refusal(said(0, "No plums", ""), COMMAND " did not answer with JSON", IN_A_TERMINAL);
    expect_refusal(said(1, "", "warming up\n  the well is dry \r\n\n"),
                   COMMAND " failed: the well is dry", IN_A_TERMINAL);
    expect_refusal(said(0, "", "a warning\nno orchard is open\n"), COMMAND " did not answer with JSON: no orchard is open",
                   IN_A_TERMINAL);
    expect_refusal(said(3, "", " \n"), COMMAND " ended with 3", IN_A_TERMINAL);
}

static void memory_that_runs_out_is_no_refusal(int exit_code, allocation_failure_mode mode) {
    cli_quiet_answer answer = said(exit_code, "picking", "the ladder broke");
    int has_failed = 1;
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        cJSON *refusal = NULL;
        int64_t blocks = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        cJSON *value = spisor_program_said_json(&answer, COMMAND, &refusal);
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
    memory_that_runs_out_is_no_refusal(0, FAIL_ONE_ALLOCATION);
    memory_that_runs_out_is_no_refusal(1, FAIL_ONE_ALLOCATION);
    memory_that_runs_out_is_no_refusal(0, FAIL_EVERY_LATER_ALLOCATION);
    memory_that_runs_out_is_no_refusal(1, FAIL_EVERY_LATER_ALLOCATION);
    return check_summary("command_answer_test");
}
