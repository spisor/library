#include "setting_value.h"

#include <stdio.h>
#include <string.h>

#include "config_conversion.h"
#include "runtime/ui.h"

#define DETAIL_BYTES 4096

static const char *type_name(const cJSON *declaration) {
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(declaration, "type");
    return cJSON_IsString(type) ? type->valuestring : "text";
}

static uint32_t kind_of(const cJSON *declaration) {
    return runtime_field_kind_named(type_name(declaration));
}

static int is_text_shape(const cJSON *shape) {
    return cJSON_IsString(shape) &&
           (strcmp(shape->valuestring, "text") == 0 || strcmp(shape->valuestring, "non-empty-text") == 0);
}

/** Whether shape is a one-member record of member holding a text shape. */
static int is_text_collection(const cJSON *shape, const char *member) {
    return cJSON_IsObject(shape) && cJSON_GetArraySize(shape) == 1 &&
           is_text_shape(cJSON_GetObjectItemCaseSensitive(shape, member));
}

static int narrows(uint32_t kind, const cJSON *shape) {
    switch (kind) {
    case RUNTIME_UI_FIELD_LIST:
        return is_text_collection(shape, "list");
    case RUNTIME_UI_FIELD_KEY_VALUE:
        return is_text_collection(shape, "record");
    case RUNTIME_UI_FIELD_STRUCTURED:
        return 1;
    default:
        return 0;
    }
}

runtime_declared_shape runtime_check_declared_shape(const cJSON *declaration, spisor_shape_fault *fault) {
    const cJSON *shape = cJSON_GetObjectItemCaseSensitive(declaration, "shape");
    if (shape == NULL) {
        return RUNTIME_SHAPE_ABSENT;
    }
    if (!spisor_shape_is_readable(shape, fault)) {
        return RUNTIME_SHAPE_UNREADABLE;
    }
    return narrows(kind_of(declaration), shape) ? RUNTIME_SHAPE_NARROWS : RUNTIME_SHAPE_ON_A_KIND_IT_CANNOT_NARROW;
}

static int fail_at(spisor_shape_fault *fault, const char *expected, const char *found) {
    fault->expected = expected;
    fault->found = found;
    return 0;
}

static int fail_at_index(spisor_shape_fault *fault, int index, const char *expected, const char *found) {
    snprintf(fault->path, fault->path_bytes, "[%d]", index);
    return fail_at(fault, expected, found);
}

static int is_choice(const cJSON *declaration, const char *text) {
    const cJSON *choice;
    cJSON_ArrayForEach(choice, cJSON_GetObjectItemCaseSensitive(declaration, "choices")) {
        if (cJSON_IsString(choice) && strcmp(choice->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

static int holds_choice(const cJSON *declaration, const cJSON *value, spisor_shape_fault *fault) {
    if (!cJSON_IsString(value)) {
        return fail_at(fault, "one of its choices", spisor_shape_found(value));
    }
    return is_choice(declaration, value->valuestring) || fail_at(fault, "one of its choices", "text that is no choice");
}

static int is_listed_before(const cJSON *list, const cJSON *item) {
    const cJSON *earlier;
    cJSON_ArrayForEach(earlier, list) {
        if (earlier == item) {
            return 0;
        }
        if (strcmp(earlier->valuestring, item->valuestring) == 0) {
            return 1;
        }
    }
    return 0;
}

static int holds_choices(const cJSON *declaration, const cJSON *value, spisor_shape_fault *fault) {
    const cJSON *item;
    int index = 0;
    if (!cJSON_IsArray(value)) {
        return fail_at(fault, "a list of its choices", spisor_shape_found(value));
    }
    cJSON_ArrayForEach(item, value) {
        if (!cJSON_IsString(item) || !is_choice(declaration, item->valuestring)) {
            return fail_at_index(fault, index, "one of its choices",
                                 cJSON_IsString(item) ? "text that is no choice" : spisor_shape_found(item));
        }
        if (is_listed_before(value, item)) {
            return fail_at_index(fault, index, "a choice not listed before", "a repeat");
        }
        index++;
    }
    return 1;
}

static int holds_texts(const cJSON *value, int is_list, spisor_shape_fault *fault) {
    const cJSON *item;
    int index = 0;
    if (is_list ? !cJSON_IsArray(value) : !cJSON_IsObject(value)) {
        return fail_at(fault, is_list ? "a list of text" : "a record of text", spisor_shape_found(value));
    }
    cJSON_ArrayForEach(item, value) {
        if (!cJSON_IsString(item)) {
            if (is_list) {
                return fail_at_index(fault, index, "text", spisor_shape_found(item));
            }
            snprintf(fault->path, fault->path_bytes, "%s", item->string);
            return fail_at(fault, "text", spisor_shape_found(item));
        }
        index++;
    }
    return 1;
}

static int holds_one(cJSON_bool held, const char *expected, const cJSON *value, spisor_shape_fault *fault) {
    return held || fail_at(fault, expected, spisor_shape_found(value));
}

/** Whether value has the JSON shape the declaration's type names; an unknown type holds nothing. */
static int holds_kind(const cJSON *declaration, const cJSON *value, spisor_shape_fault *fault) {
    switch (kind_of(declaration)) {
    case RUNTIME_UI_FIELD_TEXT:
    case RUNTIME_UI_FIELD_SECRET:
    case RUNTIME_UI_FIELD_PATH:
        return holds_one(cJSON_IsString(value), "text", value, fault);
    case RUNTIME_UI_FIELD_NUMBER:
        return holds_one(cJSON_IsNumber(value), "a number", value, fault);
    case RUNTIME_UI_FIELD_TOGGLE:
        return holds_one(cJSON_IsBool(value), "a toggle", value, fault);
    case RUNTIME_UI_FIELD_CHOICE:
        return holds_choice(declaration, value, fault);
    case RUNTIME_UI_FIELD_MULTI_CHOICE:
        return holds_choices(declaration, value, fault);
    case RUNTIME_UI_FIELD_LIST:
        return holds_texts(value, 1, fault);
    case RUNTIME_UI_FIELD_KEY_VALUE:
        return holds_texts(value, 0, fault);
    case RUNTIME_UI_FIELD_STRUCTURED:
        return 1;
    default:
        return fail_at(fault, "a value of a type runtime knows", spisor_shape_found(value));
    }
}

int runtime_setting_value_holds(const cJSON *declaration, const cJSON *value, spisor_shape_fault *fault) {
    const cJSON *shape = cJSON_GetObjectItemCaseSensitive(declaration, "shape");
    fault->path[0] = '\0';
    if (value == NULL || cJSON_IsNull(value)) {
        return 1;
    }
    return holds_kind(declaration, value, fault) && (shape == NULL || spisor_shape_holds(shape, value, fault));
}

int runtime_setting_lacks_choices(const cJSON *declaration) {
    uint32_t kind = kind_of(declaration);
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(declaration, "choices");
    return (kind == RUNTIME_UI_FIELD_CHOICE || kind == RUNTIME_UI_FIELD_MULTI_CHOICE) &&
           !(cJSON_IsArray(choices) && cJSON_GetArraySize(choices) > 0);
}

int runtime_setting_type_is_known(const cJSON *declaration) {
    return kind_of(declaration) != 0;
}

spisor_status runtime_check_setting_value(const char *written, const cJSON *declaration, const cJSON *value,
                                          spisor_refusal *refusal) {
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    char detail[DETAIL_BYTES];
    char fix[DETAIL_BYTES];
    if (runtime_setting_value_holds(declaration, value, &fault)) {
        return SPISOR_OK;
    }
    snprintf(detail, sizeof detail, "config.set(\"%s\"): the setting \"%s\" of the type %s takes %s%s%s, not %s",
             written, declaration->string, type_name(declaration), fault.expected, fault.path[0] == '\0' ? "" : " at ",
             fault.path, fault.found);
    snprintf(fix, sizeof fix, "send a value of the type and shape the manifest declares for \"%s\", or null to remove it",
             declaration->string);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}
