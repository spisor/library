#include "spisor/model_map.h"

static int is_nonempty_text(const cJSON *value) {
    return cJSON_IsString(value) && value->valuestring[0] != '\0';
}

int spisor_model_map_is_entry(const cJSON *entry) {
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "name");
    return cJSON_IsObject(entry) && is_nonempty_text(cJSON_GetObjectItemCaseSensitive(entry, "provider")) &&
           is_nonempty_text(cJSON_GetObjectItemCaseSensitive(entry, "model")) && (name == NULL || cJSON_IsString(name));
}

int spisor_model_map_is_chain(const cJSON *chain) {
    const cJSON *entry;
    if (!cJSON_IsArray(chain)) {
        return 0;
    }
    cJSON_ArrayForEach(entry, chain) {
        if (!spisor_model_map_is_entry(entry)) {
            return 0;
        }
    }
    return 1;
}

const cJSON *spisor_model_map_primary(const cJSON *chain) {
    return spisor_model_map_is_chain(chain) ? chain->child : NULL;
}

const char *spisor_model_map_fault(const cJSON *map) {
    const cJSON *chain;
    if (!cJSON_IsObject(map)) {
        return "";
    }
    cJSON_ArrayForEach(chain, map) {
        if (!spisor_model_map_is_chain(chain)) {
            return chain->string;
        }
    }
    return NULL;
}
