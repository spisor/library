#ifndef RUNTIME_JSON_MEMBERS_H
#define RUNTIME_JSON_MEMBERS_H

#include <stddef.h>

#include "cJSON.h"

/** The text of an object's member: its string, or NULL when the member is missing or not a string. */
static inline const char *runtime_json_text(const cJSON *object, const char *name) {
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, name));
}

/** Whether a JSON value is a string that is not empty. */
static inline int runtime_json_is_nonempty_text(const cJSON *value) {
    return cJSON_IsString(value) && value->valuestring[0] != '\0';
}

/** runtime_json_text, NULL for an empty string too. */
static inline const char *runtime_json_nonempty_text(const cJSON *object, const char *name) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, name);
    return runtime_json_is_nonempty_text(value) ? value->valuestring : NULL;
}

/** Adds text to object under name, adding nothing for a NULL text: 1, or 0 when memory runs out. */
static inline int runtime_json_add_text(cJSON *object, const char *name, const char *text) {
    return text == NULL || cJSON_AddStringToObject(object, name, text) != NULL;
}

#endif
