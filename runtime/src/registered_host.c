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

static int add_required(cJSON *json, const runtime_registration *registration) {
    cJSON *required = registration->requires == NULL ? NULL : cJSON_AddArrayToObject(json, "requires");
    int added = registration->requires == NULL || required != NULL;
    for (size_t index = 0; added && index < registration->requires_count; index++) {
        cJSON *id = cJSON_CreateString(registration->requires[index] == NULL ? "" : registration->requires[index]);
        added = id != NULL && cJSON_AddItemToArray(required, id);
        if (!added) {
            cJSON_Delete(id);
        }
    }
    return added;
}

int runtime_add_host_facts(cJSON *json, const runtime_registration *registration) {
    return !spisor_has_shape(registration->size, SPISOR_SHAPE_THROUGH(runtime_registration, serves_inside)) ||
           (runtime_json_add_text(json, "label", registration->label) &&
            runtime_json_add_text(json, "closing", registration->closing) &&
            runtime_json_add_text(json, "frontDoor", registration->front_door) && add_required(json, registration) &&
            (registration->serves_inside == 0 || cJSON_AddTrueToObject(json, "servesInside") != NULL));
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

/** Fills what the host requires beside its front door, an empty list kept apart from none; 0 when memory runs out. */
static int fill_required(void **storage, const cJSON *required, runtime_registration *registration) {
    static const char *const NOTHING[1] = {NULL};
    int filled = runtime_storage_texts(storage, required, &registration->requires, &registration->requires_count);
    if (filled && required != NULL && registration->requires_count == 0) {
        registration->requires = NOTHING;
    }
    return filled;
}

int runtime_fill_host_facts(void **storage, const cJSON *json, runtime_registration *registration) {
    registration->serves_inside = (uint32_t)runtime_serves_inside(json);
    return runtime_storage_copy(storage, runtime_json_text(json, "label"), &registration->label) &&
           runtime_storage_copy(storage, runtime_json_text(json, "closing"), &registration->closing) &&
           runtime_storage_copy(storage, runtime_json_text(json, "frontDoor"), &registration->front_door) &&
           fill_required(storage, required_beside(json), registration);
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
