#include "chosen_models.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "definition_support.h"
#include "spisor/value.h"

#define SETTING_TARGET "setting:"
#define NOTE "modelsChosen"

static const char MISSING[] =
    "the models you chose are missing from your settings, so choose them again or start with your own login";

const char *runtime_model_map_setting(const cJSON *manifest) {
    const cJSON *front_door = cJSON_GetObjectItemCaseSensitive(manifest, "frontDoor");
    const char *target = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(front_door, "modelMap"));
    size_t length = sizeof SETTING_TARGET - 1;
    return target != NULL && strncmp(target, SETTING_TARGET, length) == 0 && target[length] != '\0' ? target + length : NULL;
}

int runtime_is_any_model_chosen(const cJSON *map) {
    const cJSON *chain;
    if (map == NULL || cJSON_IsNull(map)) {
        return 0;
    }
    cJSON_ArrayForEach(chain, map) {
        if (!cJSON_IsArray(chain) || chain->child != NULL) {
            return 1;
        }
    }
    return !cJSON_IsObject(map);
}

/** Whether the setting at `inner` is the one at `outer` or lies in it. */
static int lies_in(const char *inner, const char *outer) {
    size_t length = strlen(outer);
    return strncmp(inner, outer, length) == 0 && (inner[length] == '.' || inner[length] == '\0');
}

int runtime_reaches_model_map(const runtime_config_request *request) {
    return request->model_map != NULL && request->plugin != NULL && request->key != NULL &&
           (lies_in(request->key, request->model_map) || lies_in(request->model_map, request->key));
}

/** The key of the note, freed; NULL when memory runs out. */
static char *note_key(const char *plugin) {
    static const char FORMAT[] = "plugins.%s." NOTE;
    size_t size = sizeof FORMAT + strlen(plugin);
    char *key = spisor_memory_allocate(size);
    if (key != NULL) {
        snprintf(key, size, FORMAT, plugin);
    }
    return key;
}

static runtime_config_request ecosystem_of(const runtime_config_request *request, const char *key) {
    runtime_config_request ecosystem = runtime_config_request_of(request->home, request->portable);
    ecosystem.names = request->names;
    ecosystem.key = key;
    return ecosystem;
}

/** Whether the note stands, in *noted. @return OK; REFUSED when its file cannot be read; OUT_OF_MEMORY. */
static spisor_status read_note(const runtime_config_request *request, int *noted, spisor_refusal *refusal) {
    char *key = note_key(request->plugin);
    runtime_config_request ecosystem = ecosystem_of(request, key);
    cJSON *value = NULL;
    int seen = 0;
    spisor_status status = key == NULL ? SPISOR_OUT_OF_MEMORY : runtime_config_sure_value(&ecosystem, &seen, &value, refusal);
    *noted = cJSON_IsTrue(value);
    cJSON_Delete(value);
    spisor_memory_release(key);
    return status;
}

/** Writes the note into `layer`, or removes it from there. */
static spisor_status write_note(const runtime_config_request *request, uint32_t layer, int stands, spisor_refusal *refusal) {
    char *key = note_key(request->plugin);
    cJSON *value = stands ? cJSON_CreateTrue() : cJSON_CreateNull();
    cJSON *previous = NULL;
    int secret = 0;
    runtime_config_request ecosystem = ecosystem_of(request, key);
    ecosystem.value = value;
    ecosystem.layer = layer;
    spisor_status status = key == NULL || value == NULL ? SPISOR_OUT_OF_MEMORY
                                                        : runtime_config_set_value(&ecosystem, &previous, &secret, refusal);
    cJSON_Delete(previous);
    cJSON_Delete(value);
    spisor_memory_release(key);
    return status;
}

/** Takes the note away wherever it stands, the layer the map is set in first. */
static spisor_status remove_note(const runtime_config_request *request, uint32_t layer, spisor_refusal *refusal) {
    uint32_t other = layer == RUNTIME_SETTINGS_LAYER_APPLICATION ? RUNTIME_SETTINGS_LAYER_PORTABLE
                                                                 : RUNTIME_SETTINGS_LAYER_APPLICATION;
    int noted = 0;
    spisor_status status = write_note(request, layer, 0, refusal);
    if (status == SPISOR_OK) {
        status = read_note(request, &noted, refusal);
    }
    return status == SPISOR_OK && noted ? write_note(request, other, 0, refusal) : status;
}

/** Whether the settings as they are now name a model, in *chosen. */
static spisor_status read_chosen(const runtime_config_request *request, int *chosen, spisor_refusal *refusal) {
    runtime_config_request asked = *request;
    cJSON *map = NULL;
    int seen = 0;
    asked.key = request->model_map;
    spisor_status status = runtime_config_sure_value(&asked, &seen, &map, refusal);
    *chosen = runtime_is_any_model_chosen(map);
    cJSON_Delete(map);
    return status;
}

static char *clause_of(const spisor_refusal *doubt) {
    const char *detail = doubt->detail == NULL ? "the settings cannot be read" : doubt->detail;
    const char *fix = doubt->fix == NULL ? "repair them" : doubt->fix;
    size_t size = strlen(detail) + strlen(fix) + sizeof ", so ";
    char *clause = spisor_memory_allocate(size);
    if (clause != NULL) {
        snprintf(clause, size, "%s, so %s", detail, fix);
    }
    return clause;
}

spisor_status runtime_tell_missing_models(const runtime_config_request *request, const cJSON *map, char **why) {
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    int noted = 0;
    *why = NULL;
    if (runtime_is_any_model_chosen(map)) {
        return SPISOR_OK;
    }
    spisor_status status = read_note(request, &noted, &doubt);
    int is_told = status != SPISOR_OUT_OF_MEMORY && (status != SPISOR_OK || noted);
    if (is_told) {
        *why = status == SPISOR_OK ? spisor_memory_duplicate_text(MISSING) : clause_of(&doubt);
    }
    spisor_refusal_release(&doubt);
    return status == SPISOR_OUT_OF_MEMORY || (is_told && *why == NULL) ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

spisor_status runtime_tell_models_in_doubt(const runtime_config_request *request, char **why, spisor_refusal *refusal) {
    runtime_config_request asked = *request;
    spisor_refusal doubt = SPISOR_INIT(spisor_refusal);
    cJSON *map = NULL;
    int seen = 0;
    asked.key = request->model_map;
    *why = NULL;
    spisor_status status = runtime_config_sure_value(&asked, &seen, &map, &doubt);
    if (status == SPISOR_OK) {
        status = runtime_tell_missing_models(request, map, why);
    } else if (status == SPISOR_REFUSED) {
        *why = clause_of(&doubt);
        status = *why == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    } else if (status == SPISOR_MALFORMED) {
        (void)spisor_refuse_as(refusal, status, doubt.detail, doubt.fix);
    }
    spisor_refusal_release(&doubt);
    cJSON_Delete(map);
    return status;
}

/** Whether what is written may name a model: all but nothing, and a map without any. */
static int may_choose(const runtime_config_request *request) {
    int is_map = strcmp(request->key, request->model_map) == 0;
    return request->value != NULL && !cJSON_IsNull(request->value) && (!is_map || runtime_is_any_model_chosen(request->value));
}

/** Drops what a set answered that is refused after all. */
static void forget_answer(const runtime_config_request *request, cJSON **previous) {
    cJSON_Delete(*previous);
    *previous = NULL;
    if (request->previous_tree != NULL) {
        spisor_value_release(request->previous_tree);
    }
    if (request->note != NULL) {
        spisor_memory_release(*request->note);
        *request->note = NULL;
    }
}

/** Has the note follow what the settings hold once they were written. */
static spisor_status note_what_is_stored(const runtime_config_request *request, uint32_t layer, spisor_refusal *refusal) {
    int chosen = 0;
    int noted = 0;
    spisor_status status = read_chosen(request, &chosen, refusal);
    if (status == SPISOR_OK) {
        status = read_note(request, &noted, refusal);
    }
    return status == SPISOR_OK && noted && !chosen ? remove_note(request, layer, refusal) : status;
}

spisor_status runtime_set_noting_models(const runtime_config_request *request, cJSON **previous, int *secret,
                                        spisor_refusal *refusal) {
    uint32_t layer = runtime_config_layer_of(request);
    int noted = 0;
    spisor_status status = read_note(request, &noted, refusal);
    int is_first = status == SPISOR_OK && !noted && may_choose(request);
    if (is_first) {
        status = write_note(request, layer, 1, refusal);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    status = runtime_config_set_unnoted(request, previous, secret, refusal);
    if (status != SPISOR_OK) {
        if (is_first) {
            (void)remove_note(request, layer, NULL);
        }
        return status;
    }
    status = note_what_is_stored(request, layer, refusal);
    if (status != SPISOR_OK) {
        forget_answer(request, previous);
    }
    return status;
}

spisor_status runtime_note_stored_models(const runtime_config_request *request, spisor_refusal *refusal) {
    runtime_config_request asked = *request;
    int noted = 0;
    asked.key = request->model_map;
    uint32_t layer = runtime_config_layer_of(&asked);
    spisor_status status = read_note(request, &noted, refusal);
    if (status != SPISOR_OK || noted) {
        return status;
    }
    status = write_note(request, layer, 1, refusal);
    return status == SPISOR_OK ? note_what_is_stored(&asked, layer, refusal) : status;
}
