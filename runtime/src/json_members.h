#ifndef RUNTIME_JSON_MEMBERS_H
#define RUNTIME_JSON_MEMBERS_H

#include <stddef.h>

#include "cJSON.h"

static inline const char *runtime_json_text(const cJSON *object, const char *name) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, name));
}

static inline int runtime_json_is_nonempty_text(const cJSON *value) {
    return cJSON_IsString(value) && value->valuestring[0] != '\0';
}

static inline const char *runtime_json_nonempty_text(const cJSON *object, const char *name) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, name);
    return runtime_json_is_nonempty_text(value) ? value->valuestring : NULL;
}

static inline int runtime_json_add_text(cJSON *object, const char *name, const char *text) {
    return text == NULL || cJSON_AddStringToObject(object, name, text) != NULL;
}

#endif
