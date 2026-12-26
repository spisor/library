#include "argument_vector.h"

#include "allocation.h"
#include "text_builder.h"

char **spisor_argument_vector(const char *executable, const cJSON *arguments) {
    char **vector = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(arguments) + 2, sizeof *vector);
    if (vector == NULL) {
        return NULL;
    }
    size_t index = 0;
    vector[index++] = (char *)executable;
    const cJSON *argument;
    cJSON_ArrayForEach(argument, arguments) {
        vector[index++] = argument->valuestring;
    }
    return vector;
}

char **spisor_environment_vector(const cJSON *environment) {
    char **vector = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(environment) + 1, sizeof *vector);
    if (vector == NULL) {
        return NULL;
    }
    size_t index = 0;
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        if (!cJSON_IsString(variable)) {
            continue;
        }
        const char *parts[3] = {variable->string, "=", variable->valuestring};
        vector[index] = spisor_joined_text(parts, 3);
        if (vector[index++] == NULL) {
            spisor_free_environment_vector(vector);
            return NULL;
        }
    }
    return vector;
}

void spisor_free_environment_vector(char **vector) {
    for (char **entry = vector; entry != NULL && *entry != NULL; entry++) {
        spisor_memory_release(*entry);
    }
    spisor_memory_release(vector);
}
