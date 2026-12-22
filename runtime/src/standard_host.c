#include "runtime/standard.h"

#include <stdio.h>
#include <string.h>

#include <weivel/host.h>

#include "answer_storage.h"
#include "definition_support.h"
#include "host_run.h"
#include "host_run_progress.h"
#include "host_run_session.h"
#include "process_environment.h"
#include "spisor/definition.h"
#include "standard_refusal.h"
#include "thread.h"
#include "json_members.h"
#include "processes_ready.h"
#include "session_wire.h"

#define PLAN_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_host_plan, storage)
#define NEXT_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_host_next, storage)
#define NO_RUN_FIX "call host's start, and this operation only once it answered OK and before its stop"
#define SECOND_START "host's start was called again before its stop"
#define ACTION_CALL_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_host_plan, action_method)
#define EXPORTS_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_host_plan, export_count)
#define IMPORTS_SHAPE SPISOR_SHAPE_THROUGH(weivel_standard_host_plan, import_count)
#define TOO_OLD_DETAIL                                                                                              \
    "host's start was asked for an action run by a program too old for the run: its plan's size holds no "          \
    "action_service and action_method"
#define TOO_OLD_FIX "run the action with a host program built against a standard whose plan holds the action's service"
#define TOO_OLD_TO_CROSS_DETAIL                                                                                     \
    "host's start was asked for a run that crosses into other layers by a program too old for it: its plan's size " \
    "holds no exports and imports"
#define TOO_OLD_TO_CROSS_FIX                                                                                        \
    "run the layer with a host program built against a standard whose plan holds exports and imports, or disable " \
    "the plugins whose calls cross between layers"

/** The one run a process makes, from host's start answering OK until its stop. */
static spisor_mutex run_lock = SPISOR_MUTEX_INIT;
static runtime_host_run *current_run;

static spisor_status refuse_malformed(spisor_refusal *refusal, const char *detail, const char *fix) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, fix);
}

static spisor_status refuse_without_run(spisor_refusal *refusal, const char *operation) {
    char detail[128];
    snprintf(detail, sizeof detail, "host's %s was called with no run started", operation);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, NO_RUN_FIX);
}

/** Fails the run, when one is started, for a call it answers MALFORMED before reading the run. */
static void fail_current_run(void) {
    spisor_mutex_lock(&run_lock);
    if (current_run != NULL) {
        runtime_host_run_fail(current_run);
    }
    spisor_mutex_unlock(&run_lock);
}

static spisor_status refuse_malformed_call(spisor_refusal *refusal, const char *detail, const char *fix) {
    fail_current_run();
    return refuse_malformed(refusal, detail, fix);
}

static spisor_status fill_libraries(void **storage, const cJSON *libraries, weivel_standard_host_plan *plan) {
    weivel_standard_host_library *filled;
    const cJSON *library;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(libraries), sizeof *filled, (void **)&filled)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    plan->libraries = filled;
    cJSON_ArrayForEach(library, libraries) {
        weivel_standard_host_library *each = &filled[plan->library_count++];
        if (!runtime_storage_copy(storage, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(library, "binary")),
                                  &each->binary) ||
            !runtime_storage_copy(storage,
                                  cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(library, "declaration")),
                                  &each->declaration)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

static spisor_status fill_plugins(void **storage, const cJSON *located, weivel_standard_host_plan *plan) {
    weivel_standard_host_plugin *filled;
    const cJSON *plugin;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(located), sizeof *filled, (void **)&filled)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    plan->plugins = filled;
    cJSON_ArrayForEach(plugin, located) {
        weivel_standard_host_plugin *each = &filled[plan->plugin_count++];
        if (!runtime_storage_copy(storage, runtime_json_text(plugin, "directory"), &each->directory) ||
            !runtime_storage_copy(storage, runtime_json_text(plugin, "manifest"), &each->manifest) ||
            !runtime_storage_copy(storage, runtime_json_text(plugin, "entry"), &each->entry)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

/** The secret the plan's crossings share, NULL for a plan whose size or crossings hold none. */
static const uint8_t *held_secret(const weivel_standard_host_plan *plan) {
    if (!spisor_has_shape(plan->size, IMPORTS_SHAPE)) {
        return NULL;
    }
    return plan->export_count > 0 ? plan->exports[0].secret : plan->import_count > 0 ? plan->imports[0].secret : NULL;
}

/**
 * Frees what a plan holds and empties it, the action's service and method and its crossings too when its `size` holds
 * them, the crossings' secret overwritten first.
 */
static void release_held_plan(weivel_standard_host_plan *plan) {
    const uint8_t *secret = plan == NULL || plan->storage == NULL ? NULL : held_secret(plan);
    if (secret != NULL) {
        spisor_overwrite((void *)secret, RUNTIME_SESSION_SECRET_BYTES);
    }
    runtime_release_stored_answer(plan, PLAN_SHAPE);
    if (plan != NULL && spisor_has_shape(plan->size, ACTION_CALL_SHAPE)) {
        plan->action_service = NULL;
        plan->action_method = NULL;
    }
    if (plan != NULL && spisor_has_shape(plan->size, IMPORTS_SHAPE)) {
        plan->exports = NULL;
        plan->export_count = 0;
        plan->imports = NULL;
        plan->import_count = 0;
    }
}

/** Fills the action's members, the service and method among them, which only a plan holding them reaches here. */
static spisor_status fill_action(void **storage, const cJSON *action, weivel_standard_host_plan *plan) {
    const spisor_value *arguments = NULL;
    spisor_status status;
    if (action == NULL) {
        return SPISOR_OK;
    }
    if (!runtime_storage_copy(storage, runtime_json_text(action, "plugin"), &plan->action_plugin) ||
        !runtime_storage_copy(storage, runtime_json_text(action, "name"), &plan->action_name) ||
        !runtime_storage_copy(storage, runtime_json_text(action, "service"), &plan->action_service) ||
        !runtime_storage_copy(storage, runtime_json_text(action, "method"), &plan->action_method)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    status = runtime_storage_value(storage, cJSON_GetObjectItemCaseSensitive(action, "arguments"), &arguments);
    if (status == SPISOR_OK) {
        memcpy(&plan->action_arguments, arguments, sizeof plan->action_arguments);
    }
    return status;
}

/** The session's secret from its hexadecimal in the storage; MALFORMED for one of another length or digit. */
static spisor_status stored_secret(void **storage, const char *hex, const uint8_t **secret) {
    uint8_t *bytes = runtime_storage_take(storage, RUNTIME_SESSION_SECRET_BYTES);
    *secret = bytes;
    return bytes == NULL                        ? SPISOR_OUT_OF_MEMORY
           : runtime_session_secret(hex, bytes) ? SPISOR_OK
                                                : SPISOR_MALFORMED;
}

static spisor_status fill_exports(void **storage, const cJSON *exports, const uint8_t *secret,
                                  weivel_standard_host_plan *plan) {
    weivel_standard_host_export *filled;
    const cJSON *export;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(exports), sizeof *filled, (void **)&filled)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    plan->exports = filled;
    cJSON_ArrayForEach(export, exports) {
        weivel_standard_host_export *each = &filled[plan->export_count++];
        each->secret = secret;
        each->secret_length = RUNTIME_SESSION_SECRET_BYTES;
        if (!runtime_storage_texts(storage, cJSON_GetObjectItemCaseSensitive(export, "capabilities"),
                                   &each->capabilities, &each->capability_count) ||
            !runtime_storage_copy(storage, runtime_json_text(export, "endpoint"), &each->endpoint)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

static spisor_status fill_imports(void **storage, const cJSON *imports, const uint8_t *secret,
                                  weivel_standard_host_plan *plan) {
    weivel_standard_host_import *filled;
    const cJSON *import;
    if (!runtime_storage_take_array(storage, (size_t)cJSON_GetArraySize(imports), sizeof *filled, (void **)&filled)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    plan->imports = filled;
    cJSON_ArrayForEach(import, imports) {
        weivel_standard_host_import *each = &filled[plan->import_count++];
        each->secret = secret;
        each->secret_length = RUNTIME_SESSION_SECRET_BYTES;
        if (!runtime_storage_copy(storage, runtime_json_text(import, "endpoint"), &each->endpoint)) {
            return SPISOR_OUT_OF_MEMORY;
        }
    }
    return SPISOR_OK;
}

/** Fills the plan's exports and imports, which only a plan holding them reaches here; none for a run crossing none. */
static spisor_status fill_crossings(void **storage, const cJSON *crossings, weivel_standard_host_plan *plan) {
    const uint8_t *secret = NULL;
    spisor_status status;
    if (crossings == NULL) {
        return SPISOR_OK;
    }
    status = stored_secret(storage, runtime_json_text(crossings, "secret"), &secret);
    if (status == SPISOR_OK) {
        status = fill_exports(storage, cJSON_GetObjectItemCaseSensitive(crossings, "exports"), secret, plan);
    }
    if (status == SPISOR_OK) {
        status = fill_imports(storage, cJSON_GetObjectItemCaseSensitive(crossings, "imports"), secret, plan);
    }
    return status;
}

/**
 * Fills an empty plan with what `run` plans.
 *
 * @implNote spisor_value is weivel_standard_value field for field (restatement_test), so the merged arguments are
 * copied into the plan as they are.
 */
static spisor_status fill_plan(const runtime_host_run *run, weivel_standard_host_plan *plan) {
    void *storage = NULL;
    spisor_status status = runtime_start_storage(&storage);
    if (status == SPISOR_OK) {
        status = fill_libraries(&storage, run->libraries, plan);
    }
    if (status == SPISOR_OK) {
        status = fill_plugins(&storage, cJSON_GetObjectItemCaseSensitive(run->located, "located"), plan);
    }
    if (status == SPISOR_OK) {
        status = fill_action(&storage, run->action, plan);
    }
    if (status == SPISOR_OK) {
        status = fill_crossings(&storage, run->anchored ? NULL : runtime_run_crossings(run), plan);
    }
    plan->storage = storage;
    if (status != SPISOR_OK) {
        release_held_plan(plan);
        return status;
    }
    plan->mode = run->mode;
    runtime_zero_beyond(plan, sizeof *plan);
    return SPISOR_OK;
}

/** Whether the consumer's plan reaches an ACTION run's service and method. */
static int can_carry_action(const runtime_host_run *run, const weivel_standard_host_plan *plan) {
    return run->mode != WEIVEL_STANDARD_HOST_ACTION || spisor_has_shape(plan->size, ACTION_CALL_SHAPE);
}

/** Whether a consumer on either side of one of the run's crossings has no provider of its own language. */
static int must_cross(const runtime_host_run *run) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(runtime_run_crossings(run), "required"));
}

/**
 * Fills the plan of the run, one that can do without its crossings then running without them when the consumer's plan
 * does not reach its exports and imports.
 */
static spisor_status plan_run(runtime_host_run *run, weivel_standard_host_plan *plan, spisor_refusal *refusal) {
    int carries_crossings = spisor_has_shape(plan->size, IMPORTS_SHAPE);
    if (!can_carry_action(run, plan)) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, TOO_OLD_DETAIL, TOO_OLD_FIX);
    }
    if (!carries_crossings && must_cross(run)) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, TOO_OLD_TO_CROSS_DETAIL, TOO_OLD_TO_CROSS_FIX);
    }
    if (!carries_crossings && !runtime_run_uncrossed(run)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return fill_plan(run, plan);
}

/** Starts the run the arguments name and fills the plan with it, holding the run until its stop. */
static spisor_status start_run(const char *const *arguments, size_t count, weivel_standard_host_plan *plan,
                               spisor_refusal *refusal) {
    cJSON *json_refusal = NULL;
    cJSON *environment = runtime_process_environment();
    runtime_host_run *run =
        environment == NULL ? NULL : runtime_host_run_start(arguments, count, environment, &json_refusal);
    spisor_status status = run == NULL ? runtime_refuse_json(refusal, json_refusal) : plan_run(run, plan, refusal);
    cJSON_Delete(environment);
    if (status == SPISOR_OK) {
        current_run = run;
    } else {
        if (run != NULL && status == SPISOR_REFUSED && refusal != NULL && refusal->detail != NULL) {
            runtime_publish_run_refusal(run, refusal->detail, refusal->fix);
        }
        runtime_host_run_end(run);
    }
    return status;
}

/** The exports and imports a caller left counted, 0 for a plan of a program compiled before it could name any. */
static size_t crossing_count(const weivel_standard_host_plan *plan) {
    size_t exports = spisor_has_shape(plan->size, EXPORTS_SHAPE) ? plan->export_count : 0;
    return exports | (spisor_has_shape(plan->size, IMPORTS_SHAPE) ? plan->import_count : 0);
}

static weivel_status start(void *context, const char *const *arguments, size_t argument_count,
                           weivel_standard_host_plan *plan, weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (!SPISOR_IS_EMPTY_COUNTED_ANSWER(plan, PLAN_SHAPE,
                                        plan->library_count | plan->plugin_count | plan->action_arguments.count |
                                            crossing_count(plan))) {
        return runtime_answer_service(spisor_refuse_shape(&filled, "host's start"), &filled, refusal);
    }
    if (!runtime_are_arguments(arguments, argument_count)) {
        status = refuse_malformed(&filled, "host's start was called with an argument that is NULL",
                                  "pass the program's arguments, each a text, and NULL only for none");
        return runtime_answer_service(status, &filled, refusal);
    }
    spisor_mutex_lock(&run_lock);
    status = current_run != NULL ? spisor_refuse_as(&filled, SPISOR_REFUSED, SECOND_START, "call stop first")
                                 : start_run(arguments, argument_count, plan, &filled);
    spisor_mutex_unlock(&run_lock);
    return runtime_answer_service(status, &filled, refusal);
}

static weivel_status started(void *context, const weivel_standard_host_outcome *outcomes, size_t outcome_count,
                             weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        fail_current_run();
        return WEIVEL_STATUS_MALFORMED;
    }
    if (outcomes == NULL && outcome_count != 0) {
        status = refuse_malformed_call(&filled, "host's started was called with no outcomes beside a count",
                                       "pass one outcome per plugin of the plan, and NULL only for none");
        return runtime_answer_service(status, &filled, refusal);
    }
    spisor_mutex_lock(&run_lock);
    status = current_run == NULL ? refuse_without_run(&filled, "started")
                                 : runtime_host_run_started(current_run, outcomes, outcome_count, &filled);
    spisor_mutex_unlock(&run_lock);
    return runtime_answer_service(status, &filled, refusal);
}

static spisor_status tick_run(int64_t now, weivel_standard_host_next *next, spisor_refusal *refusal) {
    runtime_host_next_tick answered = {0, 0};
    spisor_status status;
    spisor_mutex_lock(&run_lock);
    status = current_run == NULL ? refuse_without_run(refusal, "tick")
                                 : runtime_host_run_tick(current_run, now, &answered, refusal);
    spisor_mutex_unlock(&run_lock);
    if (status == SPISOR_OK) {
        SPISOR_CLEAR_ANSWER(next, NEXT_SHAPE);
        next->has_next = answered.has_next;
        next->next = answered.next;
        runtime_zero_beyond(next, sizeof *next);
    }
    return status;
}

static weivel_status tick(void *context, int64_t now, weivel_standard_host_next *next,
                          weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        fail_current_run();
        return WEIVEL_STATUS_MALFORMED;
    }
    if (!SPISOR_IS_EMPTY_ANSWER(next, NEXT_SHAPE)) {
        fail_current_run();
        status = spisor_refuse_shape(&filled, "host's tick");
    } else {
        status = tick_run(now, next, &filled);
    }
    return runtime_answer_service(status, &filled, refusal);
}

/**
 * @implNote spisor_value is weivel_standard_value field for field (restatement_test), so the result is handed on as
 * runtime's own tree.
 */
static weivel_status finished(void *context, const weivel_standard_value *result, const char *failure,
                              weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    spisor_status status;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        fail_current_run();
        return WEIVEL_STATUS_MALFORMED;
    }
    if ((result == NULL) == (failure == NULL)) {
        status = refuse_malformed_call(&filled,
                                       "host's finished was called with both or neither of a result and a failure",
                                       "pass the action's result, or why it threw, and NULL for the other");
        return runtime_answer_service(status, &filled, refusal);
    }
    spisor_mutex_lock(&run_lock);
    status = current_run == NULL ? refuse_without_run(&filled, "finished")
                                 : runtime_host_run_finished(current_run, (const spisor_value *)result, failure,
                                                             &filled);
    spisor_mutex_unlock(&run_lock);
    return runtime_answer_service(status, &filled, refusal);
}

static weivel_status stop(void *context, uint32_t *exit_code, weivel_standard_service_refusal *refusal) {
    spisor_refusal filled = SPISOR_INIT(spisor_refusal);
    spisor_status status = SPISOR_OK;
    runtime_host_run *run;
    (void)context;
    if (!runtime_is_usable_service_refusal(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (exit_code == NULL) {
        status = refuse_malformed(&filled, "host's stop was called without an exit code to fill",
                                  "pass the exit code the program exits with");
        return runtime_answer_service(status, &filled, refusal);
    }
    spisor_mutex_lock(&run_lock);
    run = current_run;
    current_run = NULL;
    if (run == NULL) {
        status = refuse_without_run(&filled, "stop");
    } else {
        *exit_code = run->exit_code;
        runtime_host_run_end(run);
    }
    spisor_mutex_unlock(&run_lock);
    return runtime_answer_service(status, &filled, refusal);
}

static void release_plan(void *context, weivel_standard_host_plan *plan) {
    (void)context;
    release_held_plan(plan);
}

static void release_next(void *context, weivel_standard_host_next *next) {
    (void)context;
    if (next != NULL && spisor_has_shape(next->size, NEXT_SHAPE)) {
        SPISOR_CLEAR_ANSWER(next, NEXT_SHAPE);
    }
}

static const weivel_standard_host definition = {
    sizeof(weivel_standard_host), NULL, start, started, tick, finished, stop, release_plan, release_next,
    runtime_release_service_refusal,
};

RUNTIME_DEFINITION_API const void *runtime_standard_host_definition_of(void) {
    return &definition;
}
