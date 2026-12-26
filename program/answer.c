#include "answer.h"

#include "host_path.h"
#include "json_service.h"
#include "refusal_json.h"
#include "run_result.h"
#include "spisor/allocation.h"
#include "spisor/json_value.h"

#define SHORT_OF_MEMORY "{\"refused\": {\"message\": \"memory ran out\", \"fix\": \"close some programs, then try again\"}}"

int program_write_answer(const char *result, const cJSON *answer, cJSON **refusal) {
    const char *segments[3] = {result, "..", ".."};
    char *state = runtime_joined_segments(segments, 3);
    spisor_value_tree value = SPISOR_INIT(spisor_value_tree);
    spisor_refusal why = SPISOR_INIT(spisor_refusal);
    int out_of_memory = state == NULL || spisor_value_of_json(answer, &value) != SPISOR_OK;
    int is_named = !out_of_memory && runtime_is_result_path(state, result, &out_of_memory);
    spisor_status status = is_named ? runtime_write_result(state, result, &value.root, &why) : SPISOR_MALFORMED;
    if (status == SPISOR_REFUSED) {
        *refusal = runtime_refusal(why.detail, why.fix);
    } else if (status == SPISOR_MALFORMED && !out_of_memory) {
        const char *parts[2] = {result, " is not a file in the results folder of an install"};
        *refusal = spisor_refusal_json(parts, 2, "have spisor-host install register this program");
    }
    spisor_refusal_release(&why);
    spisor_value_release(&value);
    spisor_memory_release(state);
    return status == SPISOR_OK;
}

void program_write_refused(const char *result, const cJSON *refusal) {
    cJSON *answer = refusal == NULL ? cJSON_Parse(SHORT_OF_MEMORY) : cJSON_CreateObject();
    cJSON *unwritten = NULL;
    if (answer != NULL && (refusal == NULL || cJSON_AddItemReferenceToObject(answer, "refused", (cJSON *)refusal))) {
        program_write_answer(result, answer, &unwritten);
    }
    cJSON_Delete(unwritten);
    cJSON_Delete(answer);
}
