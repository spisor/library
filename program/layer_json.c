#include "program/layer_json.h"

#include "environment_names.h"
#include "paths.h"

/** Whether json already holds name, compared as this OS compares variable names. */
static int holds_variable(const cJSON *json, const char *name) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, json) {
        if (spisor_environment_names_match(RUNTIME_HOST_IS_WINDOWS, entry->string, name)) {
            return 1;
        }
    }
    return 0;
}

cJSON *program_variables_json(const runtime_variable *variables, size_t count) {
    cJSON *json = cJSON_CreateObject();
    for (size_t index = 0; json != NULL && index < count; index++) {
        if (!holds_variable(json, variables[index].name) &&
            cJSON_AddStringToObject(json, variables[index].name, variables[index].value) == NULL) {
            cJSON_Delete(json);
            json = NULL;
        }
    }
    return json;
}

cJSON *program_layer_json(const runtime_hosts_layer *layer) {
    cJSON *json = cJSON_CreateObject();
    cJSON *arguments = json == NULL ? NULL : cJSON_AddArrayToObject(json, "arguments");
    int built = arguments != NULL && cJSON_AddStringToObject(json, "language", layer->language) != NULL &&
                cJSON_AddStringToObject(json, "hostId", layer->host_id) != NULL &&
                cJSON_AddStringToObject(json, "executable", layer->executable) != NULL;
    for (size_t index = 0; built && index < layer->argument_count; index++) {
        built = cJSON_AddItemToArray(arguments, cJSON_CreateString(layer->arguments[index]));
    }
    cJSON *environment = built ? program_variables_json(layer->environment, layer->environment_count) : NULL;
    if (environment == NULL || !cJSON_AddItemToObject(json, "environment", environment)) {
        cJSON_Delete(environment);
        cJSON_Delete(json);
        return NULL;
    }
    return json;
}
