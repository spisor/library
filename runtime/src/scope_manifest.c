#include "scope_manifest.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "config_conversion.h"
#include "merge.h"
#include "setting_value.h"
#include "spisor/definition.h"
#include "spisor/json_file.h"

#define DETAIL_BYTES 4096
#define PROBLEM_BYTES 1024
#define ACCESS_SETTING_TARGET "setting:"

static spisor_status refuse_manifest(spisor_refusal *refusal, const char *path, const char *problem,
                                     const char *fix) {
    char detail[DETAIL_BYTES];
    snprintf(detail, sizeof detail, "the manifest at %s %s", path, problem);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_setting(spisor_refusal *refusal, const char *path, const char *key, const char *problem,
                                    const char *fix) {
    char detail[DETAIL_BYTES];
    snprintf(detail, sizeof detail, "the manifest at %s declares the setting \"%s\" %s", path, key, problem);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_layer(spisor_refusal *refusal, const char *path, const char *key, const cJSON *layer) {
    static const char fix[] =
        "declare its layer as application or portable, or leave the layer out to keep it in the portable layer";
    char detail[DETAIL_BYTES];
    if (!cJSON_IsString(layer)) {
        return refuse_setting(refusal, path, key, "with a layer that is not text", fix);
    }
    snprintf(detail, sizeof detail,
             "the manifest at %s declares the setting \"%s\" in the layer \"%s\", which runtime does not know", path,
             key, layer->valuestring);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_type(spisor_refusal *refusal, const char *path, const char *key, const cJSON *type) {
    static const char fix[] = "declare its type as one of text, secret, number, toggle, choice, multi-choice, path, "
                              "list, key-value or structured, or leave the type out for text";
    char detail[DETAIL_BYTES];
    if (!cJSON_IsString(type)) {
        return refuse_setting(refusal, path, key, "with a type that is not text", fix);
    }
    snprintf(detail, sizeof detail,
             "the manifest at %s declares the setting \"%s\" with the type \"%s\", which runtime does not know", path,
             key, type->valuestring);
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
}

static spisor_status refuse_shape(spisor_refusal *refusal, const char *path, const char *key,
                                  runtime_declared_shape shape, const spisor_shape_fault *fault) {
    char problem[PROBLEM_BYTES];
    if (shape == RUNTIME_SHAPE_ON_A_KIND_IT_CANNOT_NARROW) {
        return refuse_setting(refusal, path, key, "with a shape its type cannot take",
                              "declare a shape only on a list, as a list of text or non-empty-text, on a key-value, "
                              "as a record of either, or on a structured setting");
    }
    int at_place = fault->path[0] != '\0';
    snprintf(problem, sizeof problem, "with a shape runtime cannot read: %s%s%sit expects %s, not %s",
             at_place ? "at " : "", fault->path, at_place ? " " : "", fault->expected, fault->found);
    return refuse_setting(refusal, path, key, problem,
                          "declare the shape from text, non-empty-text, number, toggle, {\"list\": shape}, "
                          "{\"record\": shape} and {\"fields\": {name: shape}, \"required\": [name]}");
}

/** The declaration's type, choices and shape checked: OK, or REFUSED naming the first that runtime cannot read. */
static spisor_status check_field(const cJSON *declaration, const char *path, spisor_refusal *refusal) {
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(declaration, "type");
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    runtime_declared_shape shape;
    if (type != NULL && !(cJSON_IsString(type) && runtime_field_kind_named(type->valuestring) != 0)) {
        return refuse_type(refusal, path, declaration->string, type);
    }
    if (!runtime_are_setting_choices(cJSON_GetObjectItemCaseSensitive(declaration, "choices"))) {
        return refuse_setting(refusal, path, declaration->string, "with choices that are not a list of texts",
                              "declare its choices as a list of texts, such as [\"light\", \"dark\"]");
    }
    if (runtime_setting_lacks_choices(declaration)) {
        return refuse_setting(refusal, path, declaration->string, "as a choice with no choices to take",
                              "declare its choices as a list of one or more texts, such as [\"light\", \"dark\"]");
    }
    shape =runtime_check_declared_shape(declaration, &fault);
    if (shape == RUNTIME_SHAPE_UNREADABLE || shape == RUNTIME_SHAPE_ON_A_KIND_IT_CANNOT_NARROW) {
        return refuse_shape(refusal, path, declaration->string, shape, &fault);
    }
    return SPISOR_OK;
}

static spisor_status check_declaration(const cJSON *declaration, const char *path, spisor_refusal *refusal) {
    const cJSON *layer = cJSON_GetObjectItemCaseSensitive(declaration, "layer");
    if (!cJSON_IsObject(declaration)) {
        return refuse_setting(refusal, path, declaration->string, "as something other than a record",
                              "declare each setting as a record, such as {\"type\": \"text\"}");
    }
    if (layer != NULL && !(cJSON_IsString(layer) && runtime_is_settings_layer_name(layer->valuestring))) {
        return refuse_layer(refusal, path, declaration->string, layer);
    }
    return check_field(declaration, path, refusal);
}

static spisor_status check_settings(const cJSON *settings, const char *path, spisor_refusal *refusal) {
    const cJSON *declaration;
    if (settings == NULL) {
        return SPISOR_OK;
    }
    if (!cJSON_IsObject(settings)) {
        return refuse_manifest(refusal, path, "declares settings that are not a record",
                               "declare settings as a record of each setting's key to its declaration");
    }
    cJSON_ArrayForEach(declaration, settings) {
        spisor_status status = check_declaration(declaration, path, refusal);
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

static spisor_status refuse_default(spisor_refusal *refusal, const char *path, const char *key,
                                    const spisor_shape_fault *fault) {
    char problem[PROBLEM_BYTES];
    int at_place = fault->path[0] != '\0';
    snprintf(problem, sizeof problem, "with a default in config.defaults its declaration refuses: it takes %s%s%s, not %s",
             fault->expected, at_place ? " at " : "", fault->path, fault->found);
    return refuse_setting(refusal, path, key, problem,
                          "give the setting a default of its type, choices and shape, or leave the default out");
}

/** Every declared setting's default in `config.defaults`, checked against its declaration as a set would check it. */
static spisor_status check_defaults(const runtime_scope_manifest *manifest, const char *path,
                                    spisor_refusal *refusal) {
    const cJSON *defaults = cJSON_GetObjectItemCaseSensitive(manifest->config, "defaults");
    const cJSON *declaration;
    char place[256];
    spisor_shape_fault fault = {place, sizeof place, NULL, NULL};
    if (!cJSON_IsObject(defaults)) {
        return SPISOR_OK;
    }
    cJSON_ArrayForEach(declaration, manifest->settings) {
        if (!runtime_setting_value_holds(declaration, runtime_walk(defaults, declaration->string), &fault)) {
            return refuse_default(refusal, path, declaration->string, &fault);
        }
    }
    return SPISOR_OK;
}

/** Whether one dotted key is the other, or lies inside it. */
static int keys_overlap(const char *key, const char *other) {
    size_t key_length = strlen(key);
    size_t other_length = strlen(other);
    size_t shorter = key_length < other_length ? key_length : other_length;
    if (strncmp(key, other, shorter) != 0) {
        return 0;
    }
    return key_length == other_length || (key_length < other_length ? other[shorter] : key[shorter]) == '.';
}

static int is_secret_declaration(const cJSON *declaration) {
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(declaration, "type"));
    return type != NULL && strcmp(type, "secret") == 0;
}

/** The declared secret setting a `setting:<key>` target overlaps, NULL when none. */
static const char *secret_named(const cJSON *settings, const char *key) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, settings) {
        if (declaration->string != NULL && is_secret_declaration(declaration) && keys_overlap(key, declaration->string)) {
            return declaration->string;
        }
    }
    return NULL;
}

/** Whether a dotted key has a segment of digits alone, which a settings read takes as an index into a list. */
static int has_index_segment(const char *key) {
    const char *segment = key;
    while (segment != NULL) {
        size_t length = strcspn(segment, ".");
        if (length > 0 && strspn(segment, "0123456789") == length) {
            return 1;
        }
        segment = segment[length] == '.' ? segment + length + 1 : NULL;
    }
    return 0;
}

/**
 * Refuses an access target naming a secret setting, or one reaching into a list.
 *
 * @implNote A secret lives in the secret store, which the plugin writes through weivel.secrets, so a target held there
 * would be the plugin's to move (rev 349). A list element cannot be read from the access store alone, so such a target
 * could never be reached.
 */
static spisor_status check_access_settings(const runtime_scope_manifest *manifest, const char *path,
                                           spisor_refusal *refusal) {
    const cJSON *entry;
    size_t prefix = strlen(ACCESS_SETTING_TARGET);
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(manifest->manifest, "access")) {
        const char *target = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "target"));
        const char *key = target != NULL && strncmp(target, ACCESS_SETTING_TARGET, prefix) == 0 ? target + prefix : NULL;
        const char *secret = key == NULL ? NULL : secret_named(manifest->settings, key);
        if (key != NULL && has_index_segment(key)) {
            char problem[PROBLEM_BYTES];
            snprintf(problem, sizeof problem, "names %s, a key reaching into a list, as an access target", key);
            return refuse_manifest(refusal, path, problem,
                                   "name a setting outside any list, a text holding the url, as the target");
        }
        if (secret != NULL) {
            char problem[PROBLEM_BYTES];
            snprintf(problem, sizeof problem, "names the secret setting %s as an access target", secret);
            return refuse_manifest(refusal, path, problem,
                                   "name a setting that is not a secret as the target, since the plugin writes its "
                                   "own secrets");
        }
    }
    return SPISOR_OK;
}

static spisor_status check_manifest(const runtime_scope_manifest *manifest, const char *path,
                                    spisor_refusal *refusal) {
    if (!cJSON_IsObject(manifest->manifest)) {
        return refuse_manifest(refusal, path, "is not a JSON object", "write the manifest as one JSON object");
    }
    if (manifest->id == NULL) {
        return refuse_manifest(refusal, path, "carries no id", "give the manifest its plugin id as the text id");
    }
    if (manifest->config != NULL && !cJSON_IsObject(manifest->config)) {
        return refuse_manifest(refusal, path, "declares a config that is not a record",
                               "declare config as a record, its defaults and name inside it, or leave it out");
    }
    spisor_status status = check_settings(manifest->settings, path, refusal);
    if (status == SPISOR_OK) {
        status = check_access_settings(manifest, path, refusal);
    }
    return status == SPISOR_OK ? check_defaults(manifest, path, refusal) : status;
}

static spisor_status refuse_unread(spisor_json_file_state state, const char *path, spisor_refusal *refusal) {
    if (state == SPISOR_JSON_FILE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (state == SPISOR_JSON_FILE_ABSENT) {
        return refuse_manifest(refusal, path, "does not exist", "pass the path of the plugin's manifest file");
    }
    return refuse_manifest(refusal, path, "cannot be read as JSON", "repair the manifest, then start the host again");
}

spisor_status runtime_read_scope_manifest(const char *path, runtime_scope_manifest *manifest,
                                          spisor_refusal *refusal) {
    spisor_json_file_state state = SPISOR_JSON_FILE_ABSENT;
    spisor_status status;
    memset(manifest, 0, sizeof *manifest);
    manifest->manifest = spisor_read_json_file(path, &state);
    if (manifest->manifest == NULL) {
        return refuse_unread(state, path, refusal);
    }
    manifest->id = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(manifest->manifest, "id"));
    manifest->config = cJSON_GetObjectItemCaseSensitive(manifest->manifest, "config");
    manifest->settings = cJSON_GetObjectItemCaseSensitive(manifest->manifest, "settings");
    status = check_manifest(manifest, path, refusal);
    if (status != SPISOR_OK) {
        runtime_scope_manifest_free(manifest);
    }
    return status;
}

void runtime_scope_manifest_free(runtime_scope_manifest *manifest) {
    cJSON_Delete(manifest->manifest);
    memset(manifest, 0, sizeof *manifest);
}

spisor_status runtime_check_scope_plugin(const runtime_config_request *request, const char *manifest_path,
                                         spisor_refusal *refusal) {
    spisor_refusal checked = SPISOR_INIT(spisor_refusal);
    spisor_status status = runtime_config_check_request(request, &checked);
    char detail[DETAIL_BYTES];
    if (status != SPISOR_MALFORMED) {
        spisor_refusal_release(&checked);
        return status;
    }
    snprintf(detail, sizeof detail, "the manifest at %s is refused: %s", manifest_path,
             checked.detail == NULL ? "its plugin cannot be located" : checked.detail);
    status = spisor_refuse_as(refusal, SPISOR_REFUSED, detail, checked.fix);
    spisor_refusal_release(&checked);
    return status;
}
