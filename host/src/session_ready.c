#include "session_ready.h"

#include "host_definition.h"
#include "host_service.h"
#include "own_login.h"
#include "paths.h"
#include "processes_ready.h"
#include "ready_timeout.h"
#include "runtime/processes.h"
#include "user_home.h"

static cJSON *awaited(const host_context *context, const char *host_id, double pid, uint32_t planned,
                      cJSON **refusal) {
    const runtime_processes_definition *processes = runtime_processes_definition_of();
    runtime_processes_await_argument argument = SPISOR_INIT(runtime_processes_await_argument);
    runtime_processes_await_answer answer = SPISOR_INIT(runtime_processes_await_answer);
    spisor_refusal declined = SPISOR_INIT(spisor_refusal);
    argument.state = context->state;
    argument.host_id = host_id;
    argument.pid = (int64_t)pid;
    argument.timeout_milliseconds = (int64_t)host_ready_timeout_milliseconds();
    argument.planned = planned;
    spisor_status status = processes->await_ready(processes->context, &argument, &answer, &declined);
    cJSON *environment =
        status == SPISOR_OK ? host_variables_json(answer.environment, answer.environment_count) : NULL;
    *refusal = status == SPISOR_OK ? NULL : host_refusal_json(&declined);
    processes->release_await_answer(processes->context, &answer);
    processes->release_refusal(processes->context, &declined);
    return environment;
}

cJSON *host_await_session_environment(const host_context *context, const char *host_id, double pid, cJSON **refusal) {
    return awaited(context, host_id, pid, 0, refusal);
}

cJSON *host_await_session_planned(const host_context *context, const char *host_id, double pid, cJSON **refusal) {
    return awaited(context, host_id, pid, 1, refusal);
}

static int is_same_name(const char *left, const char *right) {
    return runtime_environment_names_match(RUNTIME_HOST_IS_WINDOWS, left, right);
}

static void remove_name(cJSON *environment, const char *name) {
    cJSON *variable = environment->child;
    while (variable != NULL) {
        cJSON *next = variable->next;
        if (is_same_name(variable->string, name)) {
            cJSON_DeleteItemFromObjectCaseSensitive(environment, variable->string);
        }
        variable = next;
    }
}

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

cJSON *host_application_environment(const cJSON *base, const cJSON *published, const cJSON *models,
                                    const cJSON *standard) {
    const cJSON *proxy = member(member(standard, "application"), "proxy");
    const char *placeholder = cJSON_GetStringValue(member(member(proxy, "placeholder"), "variable"));
    const char *token = placeholder == NULL ? NULL : cJSON_GetStringValue(member(published, placeholder));
    int out_of_memory = 0;
    int own_login =
        token != NULL && host_has_own_login(base, member(proxy, "ownLogin"), placeholder, token, &out_of_memory);
    cJSON *handed = out_of_memory ? NULL : cJSON_Duplicate(published, 1);
    cJSON *merged;
    if (handed != NULL && own_login) {
        cJSON_DeleteItemFromObjectCaseSensitive(handed, placeholder);
    }
    merged = handed == NULL ? NULL : host_overlay_environment(base, handed);
    cJSON_Delete(handed);
    handed = merged;
    merged = handed == NULL ? NULL : host_overlay_environment(handed, models);
    cJSON_Delete(handed);
    return merged;
}

cJSON *host_overlay_environment(const cJSON *base, const cJSON *published) {
    cJSON *merged = cJSON_Duplicate(base, 1);
    for (const cJSON *variable = published == NULL ? NULL : published->child; merged != NULL && variable != NULL;
         variable = variable->next) {
        remove_name(merged, variable->string);
        if (!cJSON_IsString(variable) || !cJSON_AddItemToObject(merged, variable->string, cJSON_Duplicate(variable, 1))) {
            cJSON_Delete(merged);
            merged = NULL;
        }
    }
    return merged;
}
