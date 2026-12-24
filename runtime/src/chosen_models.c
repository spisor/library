#include "chosen_models.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"

#define SETTING_TARGET "setting:"
#define NOTE "modelsChosen"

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

/** Whether the note stands; -1 when memory runs out. */
static int is_noted(const runtime_config_request *request) {
    runtime_config_request ecosystem = runtime_config_request_of(request->home, request->portable);
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    cJSON *values = NULL;
    ecosystem.names = request->names;
    spisor_status status = runtime_config_all_values(&ecosystem, &values, &refused);
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(values, "plugins");
    int noted = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(plugins, request->plugin), NOTE));
    cJSON_Delete(values);
    spisor_refusal_release(&refused);
    return status == SPISOR_OUT_OF_MEMORY ? -1 : noted;
}

int runtime_are_models_missing(const runtime_config_request *request, const cJSON *map, int *out_of_memory) {
    int noted = runtime_is_any_model_chosen(map) ? 0 : is_noted(request);
    *out_of_memory = noted < 0;
    return noted > 0;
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

int runtime_note_chosen_models(const runtime_config_request *request, cJSON **refusal) {
    int noted = is_noted(request);
    *refusal = NULL;
    if (noted != 0) {
        return noted > 0;
    }
    char *key = note_key(request->plugin);
    cJSON *stands = cJSON_CreateTrue();
    int written = key != NULL && stands != NULL &&
                  runtime_set_ecosystem_setting(request->home, request->portable, key, stands, RUNTIME_SETTINGS_LAYER_APPLICATION, refusal);
    cJSON_Delete(stands);
    spisor_memory_release(key);
    return written;
}
