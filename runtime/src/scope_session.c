#include "plugin_scope.h"

#include <string.h>

#include "allocation.h"
#include "definition_support.h"
#include "json_members.h"
#include "sendable_text.h"
#include "session_teller.h"
#include "spisor/definition.h"
#include "standard_refusal.h"

#define QUESTION_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_question, service)
#define PLUGINS_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_plugins, storage)
#define SWITCHED_OFF_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_switched_off, storage)

static int is_awaited(uint32_t state) {
    return state == RUNTIME_SESSION_STARTING || state == RUNTIME_SESSION_LATE || state == RUNTIME_SESSION_PAUSED ||
           state == RUNTIME_SESSION_NOT_REACHED;
}

/** @implNote A reason holds a plugin's own words, which on a screen could break the line, move the cursor or hide text. */
static void keep_to_one_line(char *text) {
    for (; *text != '\0'; text++) {
        unsigned char byte = (unsigned char)*text;
        size_t unseen = runtime_begins_with_unseen(text) ? (byte == 0xE2 ? 3 : 2) : byte < 0x20 || byte == 0x7F ? 1 : 0;
        if (unseen > 0) {
            memset(text, ' ', unseen);
            text += unseen - 1;
        }
    }
}

/** The plugins told, their texts borrowed from it, which `storage` keeps behind them. */
typedef struct told_plugins {
    cJSON *told;
    runtime_session_plugin plugins[1];
} told_plugins;

static void fill_plugin(const cJSON *told, runtime_session_plugin *plugin) {
    char *reason = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(told, "reason"));
    uint32_t state = (uint32_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(told, "state"));
    keep_to_one_line(reason);
    *plugin = (runtime_session_plugin){runtime_json_text(told, "id"), state, state == RUNTIME_SESSION_SERVES,
                                       is_awaited(state) ? 1u : 0u, state == RUNTIME_SESSION_ENABLED_SINCE,
                                       state == RUNTIME_SESSION_SWITCHED_OFF, reason};
}

/** Fills answer from told, which it takes; OUT_OF_MEMORY, told then freed. */
static spisor_status fill_plugins(cJSON *told, runtime_session_plugins *answer) {
    size_t count = (size_t)cJSON_GetArraySize(told);
    told_plugins *kept = spisor_memory_allocate(sizeof *kept + count * sizeof kept->plugins[0]);
    const cJSON *each;
    size_t index = 0;
    if (kept == NULL) {
        cJSON_Delete(told);
        return SPISOR_OUT_OF_MEMORY;
    }
    kept->told = told;
    cJSON_ArrayForEach(each, told) {
        fill_plugin(each, &kept->plugins[index++]);
    }
    answer->plugins = count == 0 ? NULL : kept->plugins;
    answer->plugin_count = count;
    answer->storage = kept;
    return SPISOR_OK;
}

static spisor_status providers_of(const runtime_session_question *question, runtime_session_plugins *answer,
                                  spisor_refusal *refusal) {
    if (question == NULL || !spisor_has_shape(question->size, QUESTION_SHAPE) || question->service == NULL ||
        question->service[0] == '\0' || !SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, PLUGINS_SHAPE, answer->plugin_count)) {
        return spisor_refuse_shape(refusal, "session's providers_of");
    }
    cJSON *refused = NULL;
    cJSON *told = runtime_session_ask(question->service, &refused);
    return told != NULL ? fill_plugins(told, answer) : runtime_refuse_json(refusal, refused);
}

static spisor_status entered_providers_of(void *context, const runtime_session_question *question,
                                          runtime_session_plugins *answer, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = providers_of(question, answer, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? answer->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static void release_plugins(void *context, runtime_session_plugins *answer) {
    if (answer == NULL || !spisor_has_shape(answer->size, PLUGINS_SHAPE)) {
        return;
    }
    told_plugins *kept = answer->storage;
    if (kept != NULL) {
        cJSON_Delete(kept->told);
    }
    spisor_memory_release(kept);
    SPISOR_CLEAR_ANSWER(answer, PLUGINS_SHAPE);
    runtime_plugin_scope_drop_answer(context, kept);
}

/** The ids told, their texts borrowed from it, which `storage` keeps behind them. */
typedef struct told_ids {
    cJSON *told;
    const char *ids[1];
} told_ids;

/** Fills answer from told, which it takes; OUT_OF_MEMORY, told then freed. */
static spisor_status fill_ids(cJSON *told, runtime_session_switched_off *answer) {
    const cJSON *ids = cJSON_GetObjectItemCaseSensitive(told, "ids");
    char *unread = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(told, "unread"));
    size_t count = (size_t)cJSON_GetArraySize(ids);
    told_ids *kept = spisor_memory_allocate(sizeof *kept + count * sizeof kept->ids[0]);
    const cJSON *each;
    size_t index = 0;
    if (kept == NULL) {
        cJSON_Delete(told);
        return SPISOR_OUT_OF_MEMORY;
    }
    kept->told = told;
    cJSON_ArrayForEach(each, ids) {
        kept->ids[index++] = each->valuestring;
    }
    if (unread != NULL) {
        keep_to_one_line(unread);
    }
    answer->ids = count == 0 ? NULL : kept->ids;
    answer->id_count = count;
    answer->unread = unread;
    answer->storage = kept;
    return SPISOR_OK;
}

static spisor_status switched_off(runtime_session_switched_off *answer, spisor_refusal *refusal) {
    if (!SPISOR_IS_EMPTY_COUNTED_ANSWER(answer, SWITCHED_OFF_SHAPE, answer->id_count)) {
        return spisor_refuse_shape(refusal, "session's switched_off");
    }
    cJSON *refused = NULL;
    cJSON *told = runtime_session_ask_switched_off(&refused);
    return told != NULL ? fill_ids(told, answer) : runtime_refuse_json(refusal, refused);
}

static spisor_status entered_switched_off(void *context, runtime_session_switched_off *answer, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = switched_off(answer, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? answer->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static void release_switched_off(void *context, runtime_session_switched_off *answer) {
    if (answer == NULL || !spisor_has_shape(answer->size, SWITCHED_OFF_SHAPE)) {
        return;
    }
    told_ids *kept = answer->storage;
    if (kept != NULL) {
        cJSON_Delete(kept->told);
    }
    spisor_memory_release(kept);
    SPISOR_CLEAR_ANSWER(answer, SWITCHED_OFF_SHAPE);
    runtime_plugin_scope_drop_answer(context, kept);
}

void runtime_scope_session_fill(runtime_plugin_scope *scope) {
    runtime_session *session = &scope->session;
    session->size = (uint32_t)sizeof *session;
    session->context = scope;
    session->providers_of = entered_providers_of;
    session->release_plugins = release_plugins;
    session->switched_off = entered_switched_off;
    session->release_switched_off = release_switched_off;
    session->release_refusal = runtime_plugin_scope_release_spisor_refusal;
    weivel_standard_scope_service *service = &scope->services[scope->service_count++];
    service->id = RUNTIME_SESSION_SERVICE;
    service->definition = session;
    service->description = runtime_session_description();
}
