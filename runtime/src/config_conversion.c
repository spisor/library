#include "config_conversion.h"

#include <stdio.h>
#include <string.h>

#include "definition_support.h"
#include "runtime/ui.h"
#include "setting_value.h"
#include "spisor/json_value.h"

#define CHANGE_SHAPE SPISOR_SHAPE_THROUGH(runtime_settings_change, layer)

static const char *const LAYER_NAMES[] = {NULL, "application", "portable"};
static const char *const FIELD_KIND_NAMES[] = {NULL,   "text", "secret",    "number",    "toggle",    "choice",
                                               "multi-choice", "path", "list", "key-value", "structured"};

int runtime_is_empty_tree(const spisor_value_tree *tree) {
    return tree != NULL && spisor_has_shape(tree->size, SPISOR_SHAPE_THROUGH(spisor_value_tree, storage)) &&
           tree->storage == NULL && tree->root.kind == SPISOR_VALUE_NONE;
}

static int is_known_layer(uint32_t layer) {
    return layer <= RUNTIME_SETTINGS_LAYER_PORTABLE;
}

uint32_t runtime_field_kind_named(const char *name) {
    for (uint32_t kind = RUNTIME_UI_FIELD_TEXT; kind <= RUNTIME_UI_FIELD_STRUCTURED; kind++) {
        if (strcmp(FIELD_KIND_NAMES[kind], name) == 0) {
            return kind;
        }
    }
    return 0;
}

int runtime_are_setting_choices(const cJSON *choices) {
    const cJSON *choice;
    if (choices == NULL) {
        return 1;
    }
    if (!cJSON_IsArray(choices)) {
        return 0;
    }
    cJSON_ArrayForEach(choice, choices) {
        if (!cJSON_IsString(choice)) {
            return 0;
        }
    }
    return 1;
}

uint32_t runtime_settings_layer_named(const char *name) {
    for (uint32_t layer = RUNTIME_SETTINGS_LAYER_APPLICATION; name != NULL && layer <= RUNTIME_SETTINGS_LAYER_PORTABLE;
         layer++) {
        if (strcmp(LAYER_NAMES[layer], name) == 0) {
            return layer;
        }
    }
    return RUNTIME_SETTINGS_LAYER_DEFAULT;
}

int runtime_is_settings_layer_name(const char *name) {
    return runtime_settings_layer_named(name) != RUNTIME_SETTINGS_LAYER_DEFAULT;
}

static spisor_status refuse_layer(spisor_refusal *refusal) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, "the argument names no known layer",
                             "send layer as a runtime_settings_layer: application, portable, or default for the "
                             "declared or default layer");
}

spisor_status runtime_record_json(const spisor_value *value, const char *what, cJSON **json, spisor_refusal *refusal) {
    spisor_status status;
    char detail[160];
    *json = NULL;
    if (value == NULL) {
        return SPISOR_OK;
    }
    status = value->kind == SPISOR_VALUE_RECORD ? spisor_json_of_value(value, json) : SPISOR_MALFORMED;
    if (status != SPISOR_MALFORMED) {
        return status;
    }
    snprintf(detail, sizeof detail, "the %s are not a well-formed record", what);
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail,
                             "send them as the manifest declares them, a record, or NULL for none");
}

spisor_status runtime_scope_request(const runtime_settings_scope *scope, runtime_config_request *request,
                                    cJSON **names, spisor_refusal *refusal) {
    spisor_status status = runtime_record_json(scope->names, "names", names, refusal);
    request->home = scope->home;
    request->portable = scope->portable;
    request->names = *names;
    return status;
}

/** Adds value, converted, under member of entry; NULL adds nothing. MALFORMED for a value no JSON holds. */
static spisor_status add_value(cJSON *entry, const char *member, const spisor_value *value) {
    cJSON *json = NULL;
    spisor_status status = value == NULL ? SPISOR_OK : spisor_json_of_value(value, &json);
    if (json != NULL && !cJSON_AddItemToObject(entry, member, json)) {
        cJSON_Delete(json);
        status = SPISOR_OUT_OF_MEMORY;
    }
    return status;
}

static spisor_status add_declaration(cJSON *declarations, const runtime_setting_declaration *declaration) {
    cJSON *entry = cJSON_CreateObject();
    int built = entry != NULL &&
                (declaration->type == NULL || cJSON_AddStringToObject(entry, "type", declaration->type) != NULL) &&
                (declaration->layer == RUNTIME_SETTINGS_LAYER_DEFAULT ||
                 cJSON_AddStringToObject(entry, "layer", LAYER_NAMES[declaration->layer]) != NULL) &&
                (declaration->remembered == 0 || cJSON_AddTrueToObject(entry, "remembered") != NULL);
    spisor_status status = built ? add_value(entry, "choices", declaration->choices) : SPISOR_OUT_OF_MEMORY;
    if (status == SPISOR_OK) {
        status = add_value(entry, "shape", declaration->shape);
    }
    if (status == SPISOR_OK && !cJSON_AddItemToObject(declarations, declaration->key, entry)) {
        status = SPISOR_OUT_OF_MEMORY;
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(entry);
    }
    return status;
}

static spisor_status refuse_declaration(const runtime_setting_declaration *declaration, spisor_refusal *refusal) {
    char detail[4096];
    if (declaration == NULL || declaration->key == NULL) {
        return spisor_refuse_as(refusal, SPISOR_MALFORMED, "a setting declaration carries no key",
                                 "send every declaration with its key, and setting_count no larger than the "
                                 "declarations sent");
    }
    snprintf(detail, sizeof detail, "the declared layer of \"%s\" is neither application nor portable",
             declaration->key);
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, "declare the setting's layer as application or portable");
}

static spisor_status refuse_unread_declaration(const char *key, const char *problem, const char *fix,
                                               spisor_refusal *refusal) {
    char detail[4096];
    snprintf(detail, sizeof detail, "the declaration of \"%s\" %s", key, problem);
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, fix);
}

/** Refuses the first declaration whose type, choices or shape runtime cannot read, as a manifest's check refuses it. */
static spisor_status check_declarations(const cJSON *declarations, spisor_refusal *refusal) {
    const cJSON *declaration;
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    cJSON_ArrayForEach(declaration, declarations) {
        runtime_declared_shape shape = runtime_check_declared_shape(declaration, &fault);
        if (!runtime_setting_type_is_known(declaration)) {
            return refuse_unread_declaration(declaration->string, "carries a type runtime does not know",
                                             "send type as one of text, secret, number, toggle, choice, multi-choice, "
                                             "path, list, key-value or structured, or NULL for text",
                                             refusal);
        }
        if (!runtime_are_setting_choices(cJSON_GetObjectItemCaseSensitive(declaration, "choices"))) {
            return refuse_unread_declaration(declaration->string, "carries choices that are not a list of texts",
                                             "send choices as a list of texts, or NULL for none", refusal);
        }
        if (runtime_setting_lacks_choices(declaration)) {
            return refuse_unread_declaration(declaration->string, "is a choice with no choices to take",
                                             "send its choices as a list of one or more texts", refusal);
        }
        if (shape == RUNTIME_SHAPE_UNREADABLE || shape == RUNTIME_SHAPE_ON_A_KIND_IT_CANNOT_NARROW) {
            return refuse_unread_declaration(declaration->string,
                                             shape == RUNTIME_SHAPE_UNREADABLE ? "carries a shape runtime cannot read"
                                                                               : "carries a shape its type cannot take",
                                             "send a shape spisor/setting_shape.h reads, only on a list, key-value "
                                             "or structured setting it narrows, or NULL for none",
                                             refusal);
        }
    }
    return SPISOR_OK;
}

spisor_status runtime_declarations_json(const runtime_setting_declaration *settings, size_t count, cJSON **json,
                                        spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    *json = NULL;
    for (size_t index = 0; index < count; index++) {
        if (settings == NULL || settings[index].key == NULL || !is_known_layer(settings[index].layer)) {
            return refuse_declaration(settings == NULL ? NULL : &settings[index], refusal);
        }
    }
    if (count == 0) {
        return SPISOR_OK;
    }
    *json = cJSON_CreateObject();
    status = *json == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    for (size_t index = 0; status == SPISOR_OK && index < count; index++) {
        status = add_declaration(*json, &settings[index]);
    }
    if (status == SPISOR_MALFORMED) {
        status = spisor_refuse_as(refusal, SPISOR_MALFORMED, "a setting declaration's choices or shape is not a "
                                  "well-formed value", "send them as spisor_value_check accepts, or NULL for none");
    } else if (status == SPISOR_OK) {
        status = check_declarations(*json, refusal);
    }
    if (status != SPISOR_OK) {
        cJSON_Delete(*json);
        *json = NULL;
    }
    return status;
}

int runtime_is_whole_change(const runtime_settings_change *change) {
    return change != NULL && spisor_has_shape(change->size, CHANGE_SHAPE);
}

spisor_status runtime_change_request(const runtime_settings_change *change, runtime_config_request *request,
                                     cJSON **value, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    *value = NULL;
    if (!runtime_is_whole_change(change)) {
        return spisor_refuse_shape(refusal, "a set");
    }
    if (!is_known_layer(change->layer)) {
        return refuse_layer(refusal);
    }
    if (change->value != NULL) {
        status = spisor_json_of_value(change->value, value);
    }
    if (status == SPISOR_MALFORMED) {
        return spisor_refuse_as(refusal, status, "the value is not a well-formed value",
                                 "send the value as a spisor_value spisor_value_check accepts, of any kind but NONE");
    }
    request->key = change->key;
    request->value = *value;
    request->layer = change->layer;
    return status;
}

spisor_status runtime_tree_of_settings(const cJSON *json, spisor_value_tree *tree, spisor_refusal *refusal) {
    spisor_status status = json == NULL ? SPISOR_OK : spisor_value_of_json(json, tree);
    if (status == SPISOR_MALFORMED) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED, "the settings hold what no value tree can carry",
                                 "repair the settings files, then try again");
    }
    return status;
}

void runtime_release_tree(void *context, spisor_value_tree *tree) {
    (void)context;
    if (tree != NULL && spisor_has_shape(tree->size, SPISOR_SHAPE_THROUGH(spisor_value_tree, storage))) {
        spisor_value_release(tree);
    }
}
