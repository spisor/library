#include <string.h>

#include "allocation.h"
#include "answer_storage.h"
#include "definition_support.h"
#include "on_path.h"
#include "paths.h"
#include "runtime/detect.h"

#define ARGUMENT_SHAPE SPISOR_SHAPE_THROUGH(runtime_detect_on_path_argument, environment_count)
#define ANSWER_SHAPE SPISOR_SHAPE_THROUGH(runtime_detect_on_path_answer, storage)

static spisor_status answer_found(char *found, runtime_detect_on_path_answer *answer) {
    int copied = runtime_storage_copy(&answer->storage, found, &answer->path);
    spisor_memory_release(found);
    if (!copied) {
        runtime_release_stored_answer(answer, ANSWER_SHAPE);
        return SPISOR_OUT_OF_MEMORY;
    }
    return SPISOR_OK;
}

static spisor_status search_path(const char *binary, const cJSON *environment, runtime_detect_on_path_answer *answer) {
    char *found = NULL;
    spisor_on_path_status searched = spisor_find_on_path(RUNTIME_HOST_IS_WINDOWS, binary, environment, &found);
    if (searched == SPISOR_ON_PATH_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return searched == SPISOR_ON_PATH_ABSENT ? SPISOR_NONE : answer_found(found, answer);
}

static spisor_status on_path(void *context, const runtime_detect_on_path_argument *argument,
                             runtime_detect_on_path_answer *answer, spisor_refusal *refusal) {
    cJSON *environment = NULL;
    spisor_status status;
    (void)context;
    if (argument == NULL || !spisor_has_shape(argument->size, ARGUMENT_SHAPE) ||
        !SPISOR_IS_EMPTY_ANSWER(answer, ANSWER_SHAPE)) {
        return spisor_refuse_shape(refusal, "detect's on_path");
    }
    if (!runtime_is_environment(argument->environment, argument->environment_count)) {
        return runtime_refuse_environment(refusal);
    }
    if (argument->binary == NULL || argument->binary[0] == '\0') {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the argument carries no binary",
                                 "send binary as a command name, such as \"claude\"");
    }
    status = runtime_environment_json(argument->environment, argument->environment_count, &environment);
    if (status == SPISOR_MALFORMED) {
        return runtime_refuse_environment(refusal);
    }
    if (status == SPISOR_OK) {
        status = search_path(argument->binary, environment, answer);
    }
    cJSON_Delete(environment);
    return status;
}

static void release_answer(void *context, runtime_detect_on_path_answer *answer) {
    (void)context;
    runtime_release_stored_answer(answer, ANSWER_SHAPE);
}

static const runtime_detect_definition definition = {
    sizeof(runtime_detect_definition), NULL, on_path, release_answer, spisor_release_refusal,
};

RUNTIME_DEFINITION_API const void *runtime_detect_definition_of(void) {
    return &definition;
}
