#include "answer.h"

#include "allocation_failure.h"
#include "check.h"
#include "directory_tree.h"
#include "json_service.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

#define RESULTS SCRATCH_PATH "/answer-state/results"
#define RESULT RESULTS "/answer.json"
#define MESSAGE "a file could not be read"

/** Whether the result says why, whole; there is none where memory ran out before it was written. */
static int is_whole(void) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *text = spisor_read_file_reporting(RESULT, &length, &outcome);
    cJSON *answer = text == NULL ? NULL : cJSON_ParseWithLength((const char *)text, length);
    const cJSON *refused = cJSON_GetObjectItemCaseSensitive(answer, "refused");
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refused, "message"));
    int is_said = message != NULL && strcmp(message, MESSAGE) == 0;
    CHECK(text == NULL || is_said);
    cJSON_Delete(answer);
    spisor_memory_release(text);
    return is_said;
}

static void fail_each_allocation(allocation_failure_mode mode) {
    cJSON *refusal = runtime_refusal(MESSAGE, "repair it");
    int64_t held = spisor_memory_live_blocks();
    uint64_t attempt = 1;
    for (int is_done = 0; !is_done && attempt < 1000; attempt++) {
        remove(RESULT);
        fail_allocation(mode, attempt);
        program_write_refused(RESULT, refusal);
        is_done = !spisor_memory_failed();
        fail_allocation(mode, 0);
        if (spisor_memory_live_blocks() != held) {
            fprintf(stderr, "failing allocation %d%s left %d blocks\n", (int)attempt,
                    allocation_failure_mode_name(mode), (int)(spisor_memory_live_blocks() - held));
            check_failures++;
            held = spisor_memory_live_blocks();
        }
        int is_said = is_whole();
        CHECK(is_said || !is_done);
    }
    CHECK(attempt > 2 && attempt < 1000);
    cJSON_Delete(refusal);
}

int main(void) {
    spisor_json_use_library_allocator();
    CHECK(spisor_make_directories(RESULTS) == SPISOR_OK);
    in_every_failure_mode(fail_each_allocation);
    return check_summary("answer_test");
}
