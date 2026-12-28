#include "processes_child_start.h"
#include "allocation.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "action_cancel.h"
#include "action_inputs.h"
#include "action_manifest.h"
#include "action_declaration.h"
#include "action_setting.h"
#include "action_stays.h"
#include "exposed_input.h"
#include "held_secrets.h"
#include "hosts_layer_start.h"
#include "json_service.h"
#include "places.h"
#include "process_run.h"
#include "ready_entries.h"
#include "ready_inputs.h"
#include "refusal_json.h"
#include "registry.h"
#include "run_result.h"
#include "runtime/hosts.h"
#include "naula/json.h"
#include "json_members.h"

#define PLACES_MESSAGE "the cache and state the call names are not the places its environment resolves to"
#define PLACES_FIX "pass the cache and state that places' resolve answers for the same environment"
#define UNREADABLE_RESULT_MESSAGE "the result the action's run wrote could not be read as JSON"
#define CANCELLED_FAILURE "the action was cancelled before it finished"
#define STILL_RUNS_MESSAGE "something it started may still run, since it did not end in five seconds"
#define STILL_RUNS_FIX "look for it and end it yourself"
#define CANCEL_HELD_MESSAGE "the cancel is given to another action that is still running"
#define CANCEL_HELD_FIX "open a cancel for each action that runs at the same time"
#define EXIT_SENTENCE_SIZE 96
/** What of a character cut in two spisor_utf8_text drops at most. */
#define LONGEST_CHARACTER_CUT 3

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

/**
 * What an action is given, `shown` on its run's command line as JSON and freed with cJSON_free, and `secrets`, an
 * object handed over through a pipe, NULL for an action that takes none; and the plugin's `description` and the `input`
 * without its secrets they were read from.
 */
typedef struct given_input {
    char *shown;
    cJSON *secrets;
    cJSON *description;
    cJSON *input;
} given_input;

static void free_given(given_input *given) {
    cJSON_free(given->shown);
    runtime_free_secrets(given->secrets);
    cJSON_Delete(given->input);
    cJSON_Delete(given->description);
    memset(given, 0, sizeof *given);
}

/** Readies input as description declares it and moves its secrets into given; 0 with *refusal, or NULL out of memory. */
static int take_secrets(const runtime_child_action_request *request, const cJSON *description, cJSON *input,
                        given_input *given, cJSON **refusal) {
    int out_of_memory = 0;
    if (description != NULL && !runtime_fill_from_entry(description, request->action, input, refusal)) {
        return 0;
    }
    if (description != NULL) {
        *refusal = runtime_missing_input_refusal(description, request->action, input, 1, &out_of_memory);
    }
    if (*refusal != NULL || out_of_memory ||
        (description != NULL && !runtime_ready_inputs(description, request->action, input, refusal))) {
        return 0;
    }
    int takes = description != NULL && runtime_takes_secrets(description, request->action);
    given->secrets = takes ? runtime_take_secret_inputs(description, request->action, input) : NULL;
    return description != NULL && (!takes || given->secrets != NULL);
}

/** Splits the request's input into given, for free_given; 0 with *refusal set, or with it NULL when memory runs out. */
static int split_input(const runtime_child_action_request *request, given_input *given, cJSON **refusal) {
    memset(given, 0, sizeof *given);
    given->input = runtime_input_object(request->input, refusal);
    given->description = given->input == NULL ? NULL
                                              : runtime_installed_manifest(request->environment, request->loader_id,
                                                                           request->plugin, refusal);
    int split = given->input != NULL && take_secrets(request, given->description, given->input, given, refusal);
    given->shown = split ? cJSON_PrintUnformatted(given->input) : NULL;
    if (given->shown == NULL) {
        free_given(given);
        return 0;
    }
    return 1;
}

/** The one layer hosts.layer_start answers for the ACTION, its result written to result; NULL with *refusal. */
static cJSON *action_layer(const runtime_child_action_request *request, const char *input, const char *result,
                           cJSON **refusal) {
    runtime_hosts_layer_start_request start = {request->environment, request->loader_id, RUNTIME_HOSTS_LAYER_ACTION,
                                               request->plugin,      request->action,    input,
                                               result,              0};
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

/** *errors, freed, replaced by it without the secrets in it, NULL when there is none; 0 when memory runs out. */
static int hide_secrets(char **errors, const cJSON *secrets) {
    if (*errors == NULL || secrets == NULL) {
        return 1;
    }
    int may_be_cut = strlen(*errors) >= RUNTIME_RUN_OUTPUT_LIMIT - LONGEST_CHARACTER_CUT;
    char *hidden = may_be_cut ? runtime_cut_text_without(*errors, secrets) : runtime_text_without(*errors, secrets);
    spisor_memory_release(*errors);
    *errors = hidden;
    return hidden != NULL;
}

/** Replaces *errors by the reason the failed run wrote to result, when it wrote one; 0 when memory runs out. */
static int prefer_reason(char **errors, const char *result) {
    int out_of_memory = 0;
    char *reason = runtime_take_failure(result, &out_of_memory);
    if (reason != NULL) {
        spisor_memory_release(*errors);
        *errors = reason;
    }
    return !out_of_memory;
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

/** Has told name text in `kept`, behind what it names there already; 0 when memory runs out. */
static int add_kept(cJSON *told, const char *text) {
    const char *before = runtime_json_text(told, "kept");
    const char *parts[] = {before == NULL ? "" : before, before == NULL ? "" : ". And ", text};
    char *joined = spisor_joined_text(parts, 3);
    cJSON *kept = joined == NULL ? NULL : cJSON_CreateString(joined);
    int is_added = kept != NULL && (before == NULL ? cJSON_AddItemToObject(told, "kept", kept)
                                                   : cJSON_ReplaceItemInObjectCaseSensitive(told, "kept", kept));
    if (!is_added) {
        cJSON_Delete(kept);
    }
    spisor_memory_release(joined);
    return is_added;
}

/** answer, or else *refusal, saying too that something may still run; NULL for both when memory runs out. */
static cJSON *telling_what_runs(cJSON *answer, cJSON **refusal) {
    const char *message = runtime_json_text(*refusal, "message");
    if (answer == NULL && message != NULL) {
        const char *parts[] = {message, "; ", STILL_RUNS_MESSAGE};
        cJSON *both = spisor_refusal_json(parts, 3, STILL_RUNS_FIX);
        cJSON_Delete(*refusal);
        *refusal = both;
    } else if (answer != NULL && !add_kept(answer, STILL_RUNS_MESSAGE "; " STILL_RUNS_FIX)) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/**
 * Runs the layer's start and answers what it did. The result file is removed whatever happened once the start was
 * attempted, since a child that ran may have written it before memory ran out.
 */
static cJSON *run_layer(const cJSON *layer, const char *result, const cJSON *secrets, const runtime_secret_pipe *pipe,
                        runtime_processes_cancel *cancel, cJSON **refusal) {
    int64_t exit_code = 1;
    int out_of_memory = 0;
    int cancelled = 0;
    int may_still_run = 0;
    char *errors = NULL;
    char *problem = NULL;
    runtime_reported_run reported = {runtime_json_text(layer, "executable"),
                                     cJSON_GetObjectItemCaseSensitive(layer, "arguments"),
                                     cJSON_GetObjectItemCaseSensitive(layer, "environment"), cancel, pipe, 0};
    int ran = runtime_run_reporting_errors(&reported, &exit_code, &errors, &cancelled, &may_still_run, &problem);
    int failed = ran && exit_code != 0 && !cancelled;
    char *text = failed ? NULL : runtime_take_result(result, ran && !cancelled ? 0 : 1, &out_of_memory);
    out_of_memory = (failed && !prefer_reason(&errors, result)) || out_of_memory;
    out_of_memory = !hide_secrets(&errors, secrets) || out_of_memory;
    cJSON *answer = NULL;
    if (!ran && problem != NULL) {
        *refusal = runtime_refusal(problem, RUNTIME_REINSTALL_FIX);
    } else if (ran && cancelled && !out_of_memory) {
        answer = cancelled_answer(exit_code);
    } else if (ran && !out_of_memory) {
        answer = answer_of(exit_code, text, errors, refusal);
    }
    answer = ran && may_still_run ? telling_what_runs(answer, refusal) : answer;
    spisor_memory_release(text);
    spisor_memory_release(problem);
    spisor_memory_release(errors);
    return answer;
}

/** run_layer, handing the secrets given over in a pipe of its own. */
static cJSON *run_given(const cJSON *layer, const char *result, const given_input *given,
                        runtime_processes_cancel *cancel, cJSON **refusal) {
    runtime_secret_pipe pipe;
    if (given->secrets == NULL) {
        return run_layer(layer, result, NULL, NULL, cancel, refusal);
    }
    if (!runtime_open_secret_pipe(given->secrets, &pipe, refusal)) {
        return NULL;
    }
    cJSON *answer = run_layer(layer, result, given->secrets, &pipe, cancel, refusal);
    runtime_close_secret_pipe(&pipe);
    return answer;
}

/** Whether the run did what it was started for: one that ends with a question is run again once that was answered. */
static int is_done(const cJSON *answer) {
    return answer != NULL && !cJSON_HasObjectItem(answer, "failure") &&
           !runtime_is_question(cJSON_GetObjectItemCaseSensitive(answer, "result"));
}

static runtime_action_change change_of(const runtime_child_action_request *request, const given_input *given) {
    runtime_action_change change = {request->environment, request->loader_id, given->description, request->action,
                                    given->input, request->approved_reach, NULL};
    return change;
}

cJSON *runtime_processes_action_reach(const runtime_child_action_request *request, cJSON **refusal) {
    given_input given;
    char *reach = NULL;
    *refusal = NULL;
    if (!places_agree(request, refusal) || !split_input(request, &given, refusal)) {
        return NULL;
    }
    runtime_action_change change = change_of(request, &given);
    int adds = cJSON_HasObjectItem(runtime_action_setting(given.description, request->action), "add");
    cJSON *answer = runtime_action_reach(&change, &reach, refusal) ? cJSON_CreateObject() : NULL;
    if (answer != NULL && ((reach != NULL && cJSON_AddStringToObject(answer, "reach", reach) == NULL) ||
                           cJSON_AddBoolToObject(answer, "adds", adds) == NULL)) {
        cJSON_Delete(answer);
        answer = NULL;
    }
    spisor_memory_release(reach);
    free_given(&given);
    return answer;
}

static int is_cancel_requested(void *cancel) {
    return spisor_process_stop_is_requested(&((runtime_processes_cancel *)cancel)->stop);
}

/** Makes the change for as long as it takes or the cancel allows, *is_cancelled set when that ended the wait. */
static int make_change(const runtime_child_action_request *request, runtime_action_change *change, int *is_cancelled,
                       cJSON **refusal) {
    int was_held = 0;
    runtime_lock_wait wait = runtime_wait_for_locks(NULL);
    wait.was_held = &was_held;
    if (request->cancel != NULL) {
        wait.is_stopped = is_cancel_requested;
        wait.stop = request->cancel;
    }
    int is_made = runtime_make_action_change(change, &wait, refusal);
    *is_cancelled = !is_made && was_held && request->cancel != NULL && is_cancel_requested(request->cancel);
    return is_made;
}

/**
 * told, an answer or a refusal, naming in `kept` what could not be taken back, for the pages; RUNTIME_STAYS where memory
 * does not reach for that, and NULL, told freed, where it does not reach for this either.
 */
static cJSON *with_kept(cJSON *told, const cJSON *kept) {
    const char *parts[] = {runtime_json_text(kept, "message"), "; ", runtime_json_text(kept, "fix")};
    char *text = told == NULL || kept == NULL ? NULL : spisor_joined_text(parts, 3);
    int is_told = told != NULL && ((text != NULL && add_kept(told, text)) || add_kept(told, RUNTIME_STAYS));
    spisor_memory_release(text);
    if (!is_told) {
        cJSON_Delete(told);
        return NULL;
    }
    return told;
}

/** The refusal of a run whose change could not be taken back either, refusal freed; NULL when memory runs out. */
static cJSON *refusal_with_kept(cJSON *refusal, const cJSON *kept) {
    const char *message = runtime_json_text(refusal, "message");
    const char *parts[] = {message == NULL ? "" : message, message == NULL ? "" : "; ",
                           runtime_json_text(kept, "message")};
    cJSON *both = kept == NULL ? NULL : spisor_refusal_json(parts, 3, runtime_json_text(kept, "fix"));
    cJSON_Delete(refusal);
    return with_kept(both == NULL ? runtime_refusal(RUNTIME_STAYS_MESSAGE, RUNTIME_STAYS_FIX) : both, kept);
}

/** run_given once the setting the action declares was changed, a change it added taken back unless the run is done. */
static cJSON *run_changing(const runtime_child_action_request *request, const cJSON *layer, const char *result,
                           const given_input *given, cJSON **refusal) {
    runtime_action_change change = change_of(request, given);
    cJSON *kept = NULL;
    int is_cancelled = 0;
    if (!make_change(request, &change, &is_cancelled, refusal)) {
        if (is_cancelled) {
            cJSON_Delete(*refusal);
            *refusal = NULL;
        }
        return is_cancelled ? cancelled_answer(spisor_process_stop_exit_code()) : NULL;
    }
    cJSON *answer = run_given(layer, result, given, request->cancel, refusal);
    if (runtime_end_action_change(&change, is_done(answer), &kept)) {
        return answer;
    }
    if (answer != NULL) {
        answer = with_kept(answer, kept);
    } else {
        *refusal = refusal_with_kept(*refusal, kept);
    }
    cJSON_Delete(kept);
    return answer;
}

/** The run's answer once its cancel, when it has one, is its own; NULL with *refusal set as the run refuses. */
static cJSON *run_holding_cancel(const runtime_child_action_request *request, cJSON **refusal) {
    int out_of_memory = 0;
    char *result = NULL;
    cJSON *layer = NULL;
    cJSON *answer = NULL;
    given_input given;
    if (!places_agree(request, refusal) || !split_input(request, &given, refusal)) {
        return NULL;
    }
    result = runtime_fresh_result_path(request->state, &out_of_memory);
    if (result == NULL && !out_of_memory) {
        *refusal = runtime_refusal(RUNTIME_UNNAMED_RESULT_MESSAGE, RUNTIME_UNNAMED_RESULT_FIX);
    }
    layer = result == NULL ? NULL : action_layer(request, given.shown, result, refusal);
    answer = layer == NULL ? NULL : run_changing(request, layer, result, &given, refusal);
    free_given(&given);
    cJSON_Delete(layer);
    spisor_memory_release(result);
    return answer;
}

cJSON *runtime_processes_run_action(const runtime_child_action_request *request, cJSON **refusal) {
    *refusal = NULL;
    if (request->cancel != NULL && !spisor_process_stop_enter(&request->cancel->stop)) {
        *refusal = runtime_refusal(CANCEL_HELD_MESSAGE, CANCEL_HELD_FIX);
        return NULL;
    }
    cJSON *answer = run_holding_cancel(request, refusal);
    if (request->cancel != NULL) {
        spisor_process_stop_leave(&request->cancel->stop);
    }
    return answer;
}
