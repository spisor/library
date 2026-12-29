#include "program/service_refusal.h"

#include "allocation_failure.h"
#include "check.h"
#include "spisor/definition.h"
#include "spisor/json_allocation.h"

static void expect_refusal(spisor_status status, const char *detail, const char *fix, const char *message, const char *said_fix) {
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    why.detail = detail;
    why.fix = fix;
    cJSON *refusal = spisor_program_service_refusal("orchard", status, &why);
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message")), message, "the message");
    check_text(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "fix")), said_fix, "the fix");
    cJSON_Delete(refusal);
}

static void memory_that_runs_out_answers_nothing_of(spisor_status status, const char *detail, allocation_failure_mode mode) {
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    int is_whole = 0;
    why.detail = detail;
    for (uint64_t attempt = 1; !is_whole && attempt < 100; attempt++) {
        fail_allocation(mode, attempt);
        cJSON *refusal = spisor_program_service_refusal("orchard", status, &why);
        is_whole = !spisor_memory_failed();
        spisor_memory_fail_at(0);
        CHECK(is_whole == (refusal != NULL));
        cJSON_Delete(refusal);
        CHECK(spisor_memory_live_blocks() == 0);
    }
    CHECK(is_whole);
}

static void memory_that_runs_out_answers_nothing_and_leaves_nothing(allocation_failure_mode mode) {
    memory_that_runs_out_answers_nothing_of(SPISOR_REFUSED, "the well is dry", mode);
    memory_that_runs_out_answers_nothing_of(SPISOR_OUTCOME_UNKNOWN, NULL, mode);
}

int main(void) {
    spisor_json_use_library_allocator();
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    expect_refusal(SPISOR_REFUSED, "the well is dry", "dig deeper", "the well is dry", "dig deeper");
    expect_refusal(SPISOR_MALFORMED, "the well is dry", NULL, "the well is dry", "report it as a fault of orchard");
    expect_refusal(SPISOR_REFUSED, NULL, NULL, "a service of orchard declined and did not say why",
                   "report it as a fault of orchard");
    expect_refusal(SPISOR_OUTCOME_UNKNOWN, NULL, NULL, "it cannot be known whether a service of orchard did what it was asked",
                   "look whether it was done before you ask again");
    expect_refusal(SPISOR_OUTCOME_UNKNOWN, "the well fell silent", NULL, "the well fell silent",
                   "look whether it was done before you ask again");
    CHECK(spisor_program_service_refusal("orchard", SPISOR_OUT_OF_MEMORY, &why) == NULL);
    in_every_failure_mode(memory_that_runs_out_answers_nothing_and_leaves_nothing);
    return check_summary("service_refusal_test");
}
