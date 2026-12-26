#include "active_set_shape.h"

#include "json_members.h"

typedef int (*shape)(const cJSON *value);

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_text(const cJSON *value) {
    return cJSON_IsString(value);
}

static int is_true(const cJSON *value) {
    return cJSON_IsTrue(value);
}

static int is_object(const cJSON *value) {
    return cJSON_IsObject(value);
}

static int lacks_or_has(const cJSON *object, const char *name, shape is_shaped) {
    const cJSON *value = member(object, name);
    return value == NULL || is_shaped(value);
}

static int is_each(const cJSON *container, shape is_shaped) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, container) {
        if (!is_shaped(entry)) {
            return 0;
        }
    }
    return 1;
}

static int is_library(const cJSON *value) {
    return cJSON_IsObject(value) && lacks_or_has(value, "version", is_text);
}

static int are_libraries(const cJSON *value) {
    return cJSON_IsObject(value) && is_each(value, is_library);
}

static int is_booted(const cJSON *value) {
    return cJSON_IsObject(value) && lacks_or_has(value, "libraries", are_libraries) &&
           lacks_or_has(value, "host", is_text);
}

static int are_hosts(const cJSON *value) {
    return cJSON_IsObject(value) && is_each(value, is_booted);
}

static int is_item(const cJSON *value) {
    return runtime_json_text(value, "version") != NULL && runtime_json_text(value, "content") != NULL;
}

static int are_items(const cJSON *value) {
    return cJSON_IsObject(value) && is_each(value, is_item);
}

/** @implNote What spisor-host 0.1.0 installed is kept by version alone, since it recorded no content. */
static int is_previous_item(const cJSON *value) {
    return runtime_json_text(value, "version") != NULL;
}

static int are_previous(const cJSON *value) {
    return cJSON_IsObject(value) && is_each(value, is_previous_item);
}

static int is_row(const cJSON *value) {
    return runtime_json_text(value, "id") != NULL;
}

static int are_rows(const cJSON *value) {
    return cJSON_IsArray(value) && is_each(value, is_row);
}

static int are_objects(const cJSON *value) {
    return cJSON_IsArray(value) && is_each(value, is_object);
}

static int are_texts(const cJSON *value) {
    return cJSON_IsArray(value) && is_each(value, is_text);
}

static int is_unfinished(const cJSON *value) {
    return cJSON_IsObject(value) && lacks_or_has(value, "sources", are_objects) &&
           lacks_or_has(value, "enable", are_texts) && lacks_or_has(value, "applications", are_objects) &&
           lacks_or_has(value, "approvedCommands", are_texts) && lacks_or_has(value, "loaders", are_rows) &&
           lacks_or_has(value, "background", are_rows) && lacks_or_has(value, "nativeHosts", are_rows) &&
           lacks_or_has(value, "ownHost", is_true) && lacks_or_has(value, "javascript", is_object);
}

int runtime_is_active_set(const cJSON *set) {
    return is_booted(set) && lacks_or_has(set, "hosts", are_hosts) && lacks_or_has(set, "items", are_items) &&
           lacks_or_has(set, "previous", are_previous) && lacks_or_has(set, "unfinished", is_unfinished);
}
