#include "processes_child_start.h"
#include "allocation.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "action_cancel.h"
#include "hosts_layer_start.h"
#include "json_service.h"
#include "places.h"
#include "process_run.h"
#include "registry.h"
#include "run_result.h"
#include "runtime/hosts.h"
#include "naula/json.h"
#include "json_members.h"

#define PLACES_MESSAGE "the cache and state the call names are not the places its environment resolves to"
#define PLACES_FIX "pass the cache and state that places' resolve answers for the same environment"
#define UNREADABLE_RESULT_MESSAGE "the result the action's run wrote could not be read as JSON"
#define CANCELLED_FAILURE "the action was cancelled before it finished"
#define CANCEL_HELD_MESSAGE "the cancel is given to another action that is still running"
#define CANCEL_HELD_FIX "open a cancel for each action that runs at the same time"
#define EXIT_SENTENCE_SIZE 96

static int is_same_text(const char *left, const char *right) {
    return left != NULL && right != NULL && strcmp(left, right) == 0;
}

/** Whether the environment's places are the request's cache and state; 0 with *refusal set, NULL out of memory. */
static int places_agree(const runtime_child_action_request *request, cJSON **refusal) {
    cJSON *places = runtime_places_of_environment(request->environment, refusal);
    int agree = places != NULL && is_same_text(runtime_json_text(places, "cache"), request->cache) &&
                is_same_text(runtime_json_text(places, "state"), request->state);
    if (places != NULL && !agree) {
        *refusal = runtime_refusal(PLACES_MESSAGE, PLACES_FIX);
    }
    cJSON_Delete(places);
    return agree;
}

/** The one layer hosts.layer_start answers for the ACTION, its result written to result; NULL with *refusal. */
static cJSON *action_layer(const runtime_child_action_request *request, const char *result, cJSON **refusal) {
    runtime_hosts_layer_start_request start = {request->environment, request->loader_id, RUNTIME_HOSTS_LAYER_ACTION,
                                               request->plugin,      request->action,    request->input,
                                               result};
    cJSON *answer = runtime_hosts_layer_start(&start, refusal);
    cJSON *layer = cJSON_DetachItemFromArray(cJSON_GetObjectItemCaseSensitive(answer, "layers"), 0);
    cJSON_Delete(answer);
    return layer;
}

static int is_blank(char character) {
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

/**
 * "the action's run exited with code <exit_code>", the code unsigned, and on Windows beside it in hex when it is an
 * NTSTATUS, at or above 0x80000000, as a crash's is.
 */
static void name_exit_code(char *sentence, size_t size, int64_t exit_code) {
    int written = snprintf(sentence, size, "the action's run exited with code %" PRIu64, (uint64_t)exit_code);
#if defined(_WIN32)
    if (written > 0 && (size_t)written < size && exit_code >= 0x80000000LL) {
        snprintf(sentence + written, size - (size_t)written, " (0x%08" PRIX64 ")", (uint64_t)exit_code);
    }
#else
    (void)written;
#endif
}

/** errors without the blanks around it, else a sentence naming exit_code when nothing is left, freed; NULL out of memory. */
static char *failure_of(const char *errors, int64_t exit_code) {
    const char *start = errors == NULL ? "" : errors;
    size_t length;
    while (is_blank(*start)) {
        start++;
    }
    length = strlen(start);
    while (length > 0 && is_blank(start[length - 1])) {
        length--;
    }
    char *failure = spisor_memory_allocate(length > 0 ? length + 1 : EXIT_SENTENCE_SIZE);
    if (failure != NULL && length > 0) {
        memcpy(failure, start, length);
        failure[length] = '\0';
    } else if (failure != NULL) {
        name_exit_code(failure, EXIT_SENTENCE_SIZE, exit_code);
    }
    return failure;
}

/** text, the result the run wrote, as JSON; NULL with *refusal set when it is none, or with it NULL out of memory. */
static cJSON *result_value(const char *text, cJSON **refusal) {
    cJSON *value = NULL;
    int out_of_memory = naula_json_parse_keeping_last_value((const uint8_t *)text, strlen(text), &value,
                                                            &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    if (value == NULL && !out_of_memory) {
        *refusal = runtime_refusal(UNREADABLE_RESULT_MESSAGE, RUNTIME_REINSTALL_FIX);
    }
    return value;
}

/** {exitCode, failure, cancelled: true} for a run its cancel stopped; NULL out of memory. */
static cJSON *cancelled_answer(int64_t exit_code) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && cJSON_AddNumberToObject(answer, "exitCode", (double)exit_code) != NULL &&
                cJSON_AddStringToObject(answer, "failure", CANCELLED_FAILURE) != NULL &&
                cJSON_AddTrueToObject(answer, "cancelled") != NULL;
    if (!built) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    return answer;
}

/** {exitCode, result?, failure?}; NULL with *refusal set as result_value sets it, or with it NULL out of memory. */
static cJSON *answer_of(int64_t exit_code, const char *text, const char *errors, cJSON **refusal) {
    cJSON *value = text == NULL ? NULL : result_value(text, refusal);
    char *failure = exit_code == 0 ? NULL : failure_of(errors, exit_code);
    cJSON *answer = text != NULL && value == NULL ? NULL : cJSON_CreateObject();
    int built = answer != NULL && cJSON_AddNumberToObject(answer, "exitCode", (double)exit_code) != NULL &&
                (exit_code == 0 || (failure != NULL && cJSON_AddStringToObject(answer, "failure", failure) != NULL));
    if (built && value != NULL) {
        built = cJSON_AddItemToObject(answer, "result", value);
        value = built ? NULL : value;
    }
    if (!built) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    cJSON_Delete(value);
    spisor_memory_release(failure);
    return answer;
}

/**
 * Runs the layer's start and answers what it did. The result file is removed whatever happened once the start was
 * attempted, since a child that ran may have written it before memory ran out.
 */
static cJSON *run_layer(const cJSON *layer, const char *result, runtime_processes_cancel *cancel, cJSON **refusal) {
    int64_t exit_code = 1;
    int out_of_memory = 0;
    int cancelled = 0;
    char *errors = NULL;
    char *problem = NULL;
    runtime_reported_run reported = {runtime_json_text(layer, "executable"),
                                     cJSON_GetObjectItemCaseSensitive(layer, "arguments"),
                                     cJSON_GetObjectItemCaseSensitive(layer, "environment"), cancel};
    int ran = runtime_run_reporting_errors(&reported, &exit_code, &errors, &cancelled, &problem);
    char *text = runtime_take_result(result, ran && exit_code == 0 && !cancelled ? 0 : 1, &out_of_memory);
    cJSON *answer = NULL;
    if (!ran && problem != NULL) {
        *refusal = runtime_refusal(problem, RUNTIME_REINSTALL_FIX);
    } else if (ran && cancelled && !out_of_memory) {
        answer = cancelled_answer(exit_code);
    } else if (ran && !out_of_memory) {
        answer = answer_of(exit_code, text, errors, refusal);
    }
    spisor_memory_release(text);
    spisor_memory_release(problem);
    spisor_memory_release(errors);
    return answer;
}

/** The run's answer once its cancel, when it has one, is its own; NULL with *refusal set as the run refuses. */
static cJSON *run_holding_cancel(const runtime_child_action_request *request, cJSON **refusal) {
    int out_of_memory = 0;
    char *result = NULL;
    cJSON *layer = NULL;
    cJSON *answer = NULL;
    if (!places_agree(request, refusal)) {
        return NULL;
    }
    result = runtime_fresh_result_path(request->state, &out_of_memory);
    if (result == NULL && !out_of_memory) {
        *refusal = runtime_refusal(RUNTIME_UNNAMED_RESULT_MESSAGE, RUNTIME_UNNAMED_RESULT_FIX);
    }
    layer = result == NULL ? NULL : action_layer(request, result, refusal);
    answer = layer == NULL ? NULL : run_layer(layer, result, request->cancel, refusal);
    cJSON_Delete(layer);
    spisor_memory_release(result);
    return answer;
}

cJSON *runtime_processes_run_action(const runtime_child_action_request *request, cJSON **refusal) {
    *refusal = NULL;
    if (request->cancel != NULL && !runtime_cancel_enter(request->cancel)) {
        *refusal = runtime_refusal(CANCEL_HELD_MESSAGE, CANCEL_HELD_FIX);
        return NULL;
    }
    cJSON *answer = run_holding_cancel(request, refusal);
    if (request->cancel != NULL) {
        runtime_cancel_leave(request->cancel);
    }
    return answer;
}
