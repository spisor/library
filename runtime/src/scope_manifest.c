#include "scope_manifest.h"

#include <stdio.h>
#include <string.h>

#include "action_declaration.h"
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
    const cJSON *advanced = cJSON_GetObjectItemCaseSensitive(declaration, "advanced");
    if (advanced != NULL && !cJSON_IsBool(advanced)) {
        return refuse_setting(refusal, path, declaration->string, "with an advanced that is neither true nor false",
                              "write advanced as true for a setting few users need, or leave it out");
    }
    const cJSON *remembered = cJSON_GetObjectItemCaseSensitive(declaration, "remembered");
    if (remembered != NULL && !cJSON_IsBool(remembered)) {
        return refuse_setting(refusal, path, declaration->string, "with a remembered that is neither true nor false",
                              "write remembered as true for a setting whose loss the plugin has to know of, or leave it out");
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

/** The setting declared remembered that `declaration`, another one, overlaps, NULL when none. */
static const char *remembered_beside(const cJSON *settings, const cJSON *declaration) {
    const cJSON *other;
    cJSON_ArrayForEach(other, settings) {
        if (other != declaration && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(other, "remembered")) &&
            keys_overlap(declaration->string, other->string)) {
            return other->string;
        }
    }
    return NULL;
}

/** Whether a remembered setting could be told from an unset one: OK, or REFUSED saying why its loss would go unnoticed. */
static spisor_status check_remembered(const runtime_scope_manifest *manifest, const cJSON *declaration, const char *path,
                                      spisor_refusal *refusal) {
    char problem[PROBLEM_BYTES];
    const char *beside = remembered_beside(manifest->settings, declaration);
    const cJSON *held = runtime_walk(cJSON_GetObjectItemCaseSensitive(manifest->config, "defaults"), declaration->string);
    if (is_secret_declaration(declaration)) {
        return refuse_setting(refusal, path, declaration->string,
                              "as a secret that is remembered, which is kept in no settings file",
                              "leave remembered out: the secrets store tells a secret that is missing itself");
    }
    if (held != NULL && !cJSON_IsNull(held)) {
        return refuse_setting(refusal, path, declaration->string,
                              "as remembered beside its default in config.defaults, which would hide its loss",
                              "leave out the default, or remembered");
    }
    if (beside != NULL) {
        snprintf(problem, sizeof problem, "as remembered, though it and \"%s\", which is too, lie in one another", beside);
        return refuse_setting(refusal, path, declaration->string, problem, "declare one of the two remembered");
    }
    return SPISOR_OK;
}

static spisor_status check_all_remembered(const runtime_scope_manifest *manifest, const char *path, spisor_refusal *refusal) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, manifest->settings) {
        spisor_status status = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "remembered"))
                                   ? check_remembered(manifest, declaration, path, refusal)
                                   : SPISOR_OK;
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

/** The remembered setting that holds the setting at `key` among others, NULL when none. */
static const char *remembered_around(const cJSON *settings, const char *key) {
    const cJSON *declaration;
    cJSON_ArrayForEach(declaration, settings) {
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(declaration, "remembered")) &&
            strlen(declaration->string) < strlen(key) && keys_overlap(declaration->string, key)) {
            return declaration->string;
        }
    }
    return NULL;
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

static spisor_status refuse_access_key(spisor_refusal *refusal, const char *path, const char *format, const char *key,
                                       const char *fix) {
    char problem[PROBLEM_BYTES];
    snprintf(problem, sizeof problem, format, key);
    return refuse_manifest(refusal, path, problem, fix);
}

static int is_member_of_a_list(const cJSON *entry, const cJSON *member, const char *key) {
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "kind"));
    const char *mode = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "mode"));
    return key != NULL && cJSON_IsString(member) && member->valuestring[0] != '\0' && kind != NULL &&
           strcmp(kind, "network") == 0 && mode != NULL && (strcmp(mode, "connect") == 0 || strcmp(mode, "proxy") == 0);
}

/**
 * Refuses an access target naming a secret setting, or one reaching into a list.
 *
 * @implNote A secret lives in the secret store, which the plugin writes through weivel.secrets, so a target held there
 * would be the plugin's to move (rev 349). A list element cannot be read from the access store alone, so such a target
 * could never be reached; a list is named whole, with a `member` when it holds records. A target is kept in the access store,
 * so a remembered setting around it would be split over two files and the loss of one part go unnoticed.
 */
static spisor_status check_access_key(const runtime_scope_manifest *manifest, const char *key, const char *path,
                                      spisor_refusal *refusal) {
    const char *secret = secret_named(manifest->settings, key);
    const char *remembered = remembered_around(manifest->settings, key);
    if (has_index_segment(key)) {
        return refuse_access_key(refusal, path, "names %s, a key reaching into a list, as an access target", key,
                                 "name the list itself as the target, with the member its records hold the url in");
    }
    if (secret != NULL) {
        return refuse_access_key(refusal, path, "names the secret setting %s as an access target", secret,
                                 "name a setting that is not a secret as the target, since the plugin writes its own "
                                 "secrets");
    }
    if (remembered != NULL) {
        return refuse_access_key(refusal, path, "names a part of the remembered setting %s as an access target", remembered,
                                 "declare the part and the rest as settings of their own, and remember those");
    }
    return SPISOR_OK;
}

/** Whether a default holds nothing: none, null, or a list or record with nothing in it. */
static int is_empty_default(const cJSON *value) {
    return value == NULL || cJSON_IsNull(value) || ((cJSON_IsArray(value) || cJSON_IsObject(value)) && value->child == NULL);
}

/**
 * @implNote An entry with a member promises that the plugin reaches exactly what the user listed, which a default would
 * break: it is the manifest's own list, and stands until the user sets one.
 */
static spisor_status check_member_default(const runtime_scope_manifest *manifest, const char *key, const char *path,
                                          spisor_refusal *refusal) {
    const cJSON *defaults = cJSON_GetObjectItemCaseSensitive(manifest->config, "defaults");
    if (is_empty_default(runtime_walk(defaults, key))) {
        return SPISOR_OK;
    }
    return refuse_access_key(refusal, path, "gives the setting %s a default, though an access entry names a member of it",
                             key, "leave the default empty, since the user alone lists what such an entry reaches");
}

static spisor_status check_access_settings(const runtime_scope_manifest *manifest, const char *path,
                                           spisor_refusal *refusal) {
    const cJSON *entry;
    size_t prefix = strlen(ACCESS_SETTING_TARGET);
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(manifest->manifest, "access")) {
        const char *target = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "target"));
        const char *key = target != NULL && strncmp(target, ACCESS_SETTING_TARGET, prefix) == 0 ? target + prefix : NULL;
        const cJSON *member = cJSON_GetObjectItemCaseSensitive(entry, "member");
        spisor_status status = key == NULL ? SPISOR_OK : check_access_key(manifest, key, path, refusal);
        if (status != SPISOR_OK) {
            return status;
        }
        if (member != NULL && !is_member_of_a_list(entry, member, key)) {
            return refuse_manifest(refusal, path, "names a member on an access entry that cannot take one",
                                   "give a member only to a network entry of mode connect or proxy, as the text naming "
                                   "where each record of its setting:<key> target holds the url");
        }
        status = member == NULL ? SPISOR_OK : check_member_default(manifest, key, path, refusal);
        if (status != SPISOR_OK) {
            return status;
        }
    }
    return SPISOR_OK;
}

static spisor_status check_actions(const cJSON *description, const char *path, spisor_refusal *refusal) {
    runtime_action_input_fault fault;
    char problem[PROBLEM_BYTES];
    if (runtime_are_actions(description, &fault)) {
        return SPISOR_OK;
    }
    snprintf(problem, sizeof problem, "declares the action \"%s\"%s%s%s %s", fault.action,
             fault.input == NULL ? "" : "'s input \"", fault.input == NULL ? "" : fault.input,
             fault.input == NULL ? "" : "\"", fault.problem);
    return refuse_manifest(refusal, path, problem, fault.fix);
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
    spisor_status status = check_actions(manifest->manifest, path, refusal);
    if (status == SPISOR_OK) {
        status = check_settings(manifest->settings, path, refusal);
    }
    if (status == SPISOR_OK) {
        status = check_access_settings(manifest, path, refusal);
    }
    if (status == SPISOR_OK) {
        status = check_defaults(manifest, path, refusal);
    }
    return status == SPISOR_OK ? check_all_remembered(manifest, path, refusal) : status;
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
