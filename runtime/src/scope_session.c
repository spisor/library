#include "plugin_scope.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "chosen_models.h"
#include "definition_support.h"
#include "json_members.h"
#include "merge.h"
#include "sendable_text.h"
#include "session_entry.h"
#include "session_teller.h"
#include "spisor/definition.h"
#include "standard_refusal.h"
#include "text_copy.h"
#include "thread.h"

#define QUESTION_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_question, service)
#define PLUGINS_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_plugins, storage)
#define SETTING_QUESTION_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_setting_question, key)
#define SETTING_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_setting, storage)
#define ENTRY_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_entry, storage)
#define ENTRY_EARLIER_SHAPE SPISOR_SHAPE_THROUGH(runtime_session_entry, earlier_count)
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

/** Fills the answer with a copy of `json` or of `unread`, one of them set or neither. */
static spisor_status fill_setting(const char *json, const char *unread, runtime_session_setting *answer) {
    const char *said = json != NULL ? json : unread;
    char *kept = said == NULL ? NULL : spisor_memory_duplicate_text(said);
    if (said != NULL && kept == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (json == NULL && kept != NULL) {
        keep_to_one_line(kept);
    }
    answer->json = json != NULL ? kept : NULL;
    answer->unread = json != NULL ? NULL : kept;
    answer->storage = kept;
    return SPISOR_OK;
}

static spisor_status answer_value(const cJSON *value, runtime_session_setting *answer) {
    char *json = value == NULL ? NULL : cJSON_PrintUnformatted(value);
    spisor_status status = value != NULL && json == NULL ? SPISOR_OUT_OF_MEMORY : fill_setting(json, NULL, answer);
    cJSON_free(json);
    return status;
}

static spisor_status answer_doubt(const spisor_refusal *doubt, runtime_session_setting *answer) {
    const char *detail = doubt->detail == NULL ? "the settings cannot be read" : doubt->detail;
    const char *fix = doubt->fix == NULL ? "repair them" : doubt->fix;
    size_t size = strlen(detail) + strlen(fix) + sizeof ", so ";
    char *said = spisor_memory_allocate(size);
    if (said == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    snprintf(said, size, "%s, so %s", detail, fix);
    spisor_status status = fill_setting(NULL, said, answer);
    spisor_memory_release(said);
    return status;
}

/** Where in the setting at `key` the map at `map_key` lies: "" for the setting itself, NULL when it lies outside. */
static const char *place_of_map(const char *key, const char *map_key) {
    size_t length = strlen(key);
    if (map_key == NULL || strncmp(map_key, key, length) != 0 || (map_key[length] != '.' && map_key[length] != '\0')) {
        return NULL;
    }
    return map_key[length] == '.' ? map_key + length + 1 : map_key + length;
}

/** Whether `value`, the setting at request's key, should hold the models the user chose for this front door and does not. */
static int lacks_chosen_models(const runtime_plugin_scope *scope, const runtime_config_request *request, const cJSON *value,
                               int *out_of_memory) {
    const char *place = place_of_map(request->key, runtime_model_map_setting(scope->manifest.manifest));
    *out_of_memory = 0;
    return place != NULL &&
           runtime_are_models_missing(request, place[0] == '\0' ? value : runtime_walk(value, place), out_of_memory);
}

/** @implNote One at a time, so an older reading never replaces what a newer one saw. */
static spisor_mutex settings_lock = SPISOR_MUTEX_INIT;

static spisor_status setting(runtime_plugin_scope *scope, const runtime_session_setting_question *question,
                             runtime_session_setting *answer, spisor_refusal *refusal) {
    if (question == NULL || !spisor_has_shape(question->size, SETTING_QUESTION_SHAPE) || question->key == NULL ||
        question->key[0] == '\0' || !SPISOR_IS_EMPTY_ANSWER(answer, SETTING_SHAPE)) {
        return spisor_refuse_shape(refusal, "session's setting");
    }
    runtime_config_request request = runtime_plugin_scope_request(scope);
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    cJSON *value = NULL;
    request.key = question->key;
    spisor_mutex_lock(&settings_lock);
    spisor_status status = runtime_config_sure_value(&request, &scope->settings_seen, &value, &doubt);
    spisor_mutex_unlock(&settings_lock);
    if (status == SPISOR_OK) {
        int out_of_memory;
        int is_missing = lacks_chosen_models(scope, &request, value, &out_of_memory);
        status = out_of_memory ? SPISOR_OUT_OF_MEMORY
                 : is_missing  ? fill_setting(NULL, RUNTIME_MODELS_MISSING, answer)
                               : answer_value(value, answer);
    } else if (status != SPISOR_OUT_OF_MEMORY) {
        status = answer_doubt(&doubt, answer);
    }
    spisor_refusal_release(&doubt);
    cJSON_Delete(value);
    return status;
}

static spisor_status entered_setting(void *context, const runtime_session_setting_question *question,
                                     runtime_session_setting *answer, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = setting(context, question, answer, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? answer->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static void release_setting(void *context, runtime_session_setting *answer) {
    if (answer == NULL || !spisor_has_shape(answer->size, SETTING_SHAPE)) {
        return;
    }
    void *kept = answer->storage;
    spisor_memory_release(kept);
    SPISOR_CLEAR_ANSWER(answer, SETTING_SHAPE);
    runtime_plugin_scope_drop_answer(context, kept);
}

/** What an entry answer points into: the secret, and the earlier ones with their list. */
typedef struct entry_block {
    const char *listed[RUNTIME_EARLIER_ENTRIES];
    char earlier[RUNTIME_EARLIER_ENTRIES][RUNTIME_ENTRY_DIGITS + 1];
    char secret[RUNTIME_ENTRY_DIGITS + 1];
} entry_block;

static size_t entry_shape(const runtime_session_entry *answer) {
    return spisor_has_shape(answer->size, ENTRY_EARLIER_SHAPE) ? ENTRY_EARLIER_SHAPE : ENTRY_SHAPE;
}

/** Takes the earlier secrets into the block; answers how many. */
static size_t take_earlier(entry_block *block, const cJSON *earlier) {
    size_t count = 0;
    const cJSON *secret = NULL;
    cJSON_ArrayForEach(secret, earlier) {
        if (count < RUNTIME_EARLIER_ENTRIES) {
            snprintf(block->earlier[count], sizeof block->earlier[count], "%s", secret->valuestring);
            block->listed[count] = block->earlier[count];
            count++;
        }
    }
    return count;
}

static spisor_status fill_entry(const cJSON *told, runtime_session_entry *answer) {
    entry_block *block = spisor_memory_allocate_zeroed(1, sizeof *block);
    if (block == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    snprintf(block->secret, sizeof block->secret, "%s", runtime_json_text(told, "secret"));
    answer->secret = block->secret;
    answer->storage = block;
    if (entry_shape(answer) == ENTRY_EARLIER_SHAPE) {
        answer->earlier_count = take_earlier(block, cJSON_GetObjectItemCaseSensitive(told, "earlier"));
        answer->earlier = block->listed;
    }
    return SPISOR_OK;
}

static spisor_status entry(const runtime_plugin_scope *scope, runtime_session_entry *answer, spisor_refusal *refusal) {
    if (!SPISOR_IS_EMPTY_ANSWER(answer, ENTRY_SHAPE)) {
        return spisor_refuse_shape(refusal, "session's entry");
    }
    cJSON *refused = NULL;
    cJSON *told = runtime_session_ask_entry(scope->manifest.id, &refused);
    if (told == NULL) {
        return runtime_refuse_json(refusal, refused);
    }
    spisor_status status = fill_entry(told, answer);
    char *secret = cJSON_GetObjectItemCaseSensitive(told, "secret")->valuestring;
    spisor_overwrite(secret, strlen(secret));
    cJSON_Delete(told);
    return status;
}

static spisor_status entered_entry(void *context, runtime_session_entry *answer, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = entry(context, answer, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, status == SPISOR_OK ? answer->storage : NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static void release_entry(void *context, runtime_session_entry *answer) {
    if (answer == NULL || !spisor_has_shape(answer->size, ENTRY_SHAPE)) {
        return;
    }
    void *kept = answer->storage;
    if (kept != NULL) {
        spisor_overwrite(kept, sizeof(entry_block));
    }
    spisor_memory_release(kept);
    SPISOR_CLEAR_ANSWER(answer, entry_shape(answer));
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
    session->setting = entered_setting;
    session->release_setting = release_setting;
    session->entry = entered_entry;
    session->release_entry = release_entry;
    session->release_refusal = runtime_plugin_scope_release_spisor_refusal;
    weivel_standard_scope_service *service = &scope->services[scope->service_count++];
    service->id = RUNTIME_SESSION_SERVICE;
    service->definition = session;
    service->description = runtime_session_description();
}
