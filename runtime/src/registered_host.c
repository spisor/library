#include "registered_host.h"

#include <string.h>

#include "answer_storage.h"
#include "json_members.h"
#include "json_service.h"
#include "spisor/definition.h"

static const cJSON *required_beside(const cJSON *registration) {
    return cJSON_GetObjectItemCaseSensitive(registration, "requires");
}

const char *runtime_required_plugin(const cJSON *registration, int index) {
    const char *front_door = runtime_json_text(registration, "frontDoor");
    if (front_door != NULL && index == 0) {
        return front_door;
    }
    return cJSON_GetStringValue(cJSON_GetArrayItem(required_beside(registration), front_door == NULL ? index : index - 1));
}

int runtime_requires_plugin(const cJSON *registration, const char *id) {
    const char *required = runtime_required_plugin(registration, 0);
    for (int index = 1; required != NULL; index++) {
        if (strcmp(required, id) == 0) {
            return 1;
        }
        required = runtime_required_plugin(registration, index);
    }
    return 0;
}

int runtime_runs_session(const cJSON *registration) {
    return runtime_json_text(registration, "frontDoor") != NULL || cJSON_IsArray(required_beside(registration));
}

int runtime_serves_inside(const cJSON *registration) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(registration, "servesInside"));
}

/** The plugins standard requires beside the first, which holds the front door; NULL when memory runs out. */
static cJSON *required_beside_door(const cJSON *standard) {
    cJSON *required = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(standard, "plugins"), 1);
    cJSON_DeleteItemFromArray(required, 0);
    return required;
}

int runtime_add_standard_facts(cJSON *json, const cJSON *standard) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(standard, "application");
    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(application, "entry");
    const cJSON *front_door = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(standard, "plugins"), 0);
    int is_inside = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "runsInProcess"));
    return runtime_json_add_text(json, "label", runtime_json_text(application, "label")) &&
           runtime_json_add_text(json, "frontDoor", cJSON_GetStringValue(front_door)) &&
           runtime_add_owned(json, "requires", required_beside_door(standard)) &&
           (!is_inside || cJSON_AddTrueToObject(json, "servesInside") != NULL);
}

static int is_text_or_absent(const cJSON *json, const char *name) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(json, name);
    return value == NULL || runtime_json_is_nonempty_text(value);
}

static int is_list_of_texts(const cJSON *list) {
    const cJSON *item;
    cJSON_ArrayForEach(item, list) {
        if (!runtime_json_is_nonempty_text(item)) {
            return 0;
        }
    }
    return cJSON_IsArray(list);
}

const char *runtime_host_facts_defect(const cJSON *json) {
    const cJSON *required = required_beside(json);
    const cJSON *serves_inside = cJSON_GetObjectItemCaseSensitive(json, "servesInside");
    if (!is_text_or_absent(json, "label") || !is_text_or_absent(json, "closing")) {
        return "the registration's label or closing is no text";
    }
    if (!is_text_or_absent(json, "frontDoor") || (required != NULL && !is_list_of_texts(required))) {
        return "the registration's front door is no plugin, or what it requires is no list of plugins";
    }
    return serves_inside == NULL || cJSON_IsBool(serves_inside) ? NULL
                                                                : "the registration's servesInside is not a boolean";
}
