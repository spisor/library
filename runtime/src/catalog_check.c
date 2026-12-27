#include "catalog_check.h"
#include "allocation.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "catalog_patterns.h"
#include "catalog_schema.h"
#include "library_form.h"
#include "text_builder.h"
#include "cJSON.h"
#include "spisor/json_write.h"

#define FIX_PATTERN                                                                                               \
    "use the shape the schema's pattern requires: a plugin-style id, a semver version, a 64-character lowercase " \
    "hex sha256, or a file key of non-empty relative segments with / separators"
#define FIX_ENUM "use one of the values the schema lists for this member"
#define FIX_REQUIRED "add the missing member"
#define FIX_CONST "set the member to the value the schema requires"
#define FIX_TYPE "give the member the type the schema requires"
#define FIX_MINIMUM "use a value of at least the schema's minimum"
#define FIX_MIN_LENGTH "give the member a non-empty value"
#define FIX_OTHER "correct the member the path names"
#define FIX_APPLICATION "remove the member, which this kind of item may not carry; only a host item may have an application"
#define FIX_FILES_OR_PLATFORMS "list files, platforms, or both"
#define FIX_PACKAGE "give the package as a name, or as an object with a name and optional options"
#define FIX_INTERFACE_LANGUAGE "remove language, which an interface item does not carry: it hosts no plugin"
#define FIX_PLUGIN_RUNTIME "remove runtime: a plugin's language decides the host that runs it, and that host's item its runtime"

struct runtime_catalog_checker {
    spisor_text pointer;
    runtime_catalog_refusal *refusal;
    spisor_status status;
};

typedef runtime_catalog_checker checker;
typedef int (*key_rule)(const char *key);
typedef int (*value_rule)(checker *check, const cJSON *value);

static const char *const *list(runtime_catalog_list_index index) {
    return runtime_catalog_schema_lists[index].values;
}

static double bound(runtime_catalog_bound_index index) {
    return runtime_catalog_schema_bounds[index].value;
}

static const char *pattern(runtime_catalog_pattern_index index) {
    return runtime_catalog_schema_patterns[index].value;
}

static int fail(checker *check, const char *message, const char *fix, const char *appended) {
    spisor_text detail;
    spisor_text_start(&detail);
    spisor_text_add(&detail, "the catalog index ");
    spisor_text_add(&detail, message);
    spisor_text path;
    spisor_text_start(&path);
    spisor_text_add_bytes(&path, check->pointer.bytes == NULL ? "" : check->pointer.bytes,
                                   check->pointer.length);
    if (appended != NULL) {
        spisor_text_add_character(&path, '/');
        spisor_text_add(&path, appended);
    }
    check->status = runtime_catalog_refuse(check->refusal, spisor_text_finish(&detail), fix,
                                           spisor_text_finish(&path));
    return 0;
}

static int fail_out_of_memory(checker *check) {
    check->status = SPISOR_OUT_OF_MEMORY;
    return 0;
}

static int fail_type(checker *check, const char *type) {
    char message[32];
    snprintf(message, sizeof message, "must be %s", type);
    return fail(check, message, FIX_TYPE, NULL);
}

static int fail_required(checker *check, const char *member) {
    char message[96];
    snprintf(message, sizeof message, "must have required property '%s'", member);
    return fail(check, message, FIX_REQUIRED, member);
}

static int fail_bound(checker *check, const char *shape, runtime_catalog_bound_index index, const char *fix) {
    char message[96];
    snprintf(message, sizeof message, shape, bound(index));
    return fail(check, message, fix, NULL);
}

static int fail_pattern(checker *check, runtime_catalog_pattern_index index, const char *key) {
    spisor_text message;
    spisor_text_start(&message);
    spisor_text_add(&message, "must match pattern \"");
    spisor_text_add(&message, pattern(index));
    spisor_text_add_character(&message, '"');
    char *finished = spisor_text_finish(&message);
    int result = finished == NULL ? fail_out_of_memory(check) : fail(check, finished, FIX_PATTERN, key);
    spisor_memory_release(finished);
    return result;
}

static size_t enter(checker *check, const char *key) {
    size_t before = check->pointer.length;
    spisor_text_add_character(&check->pointer, '/');
    for (const char *at = key; *at != 0; at++) {
        if (*at == '~') {
            spisor_text_add(&check->pointer, "~0");
        } else if (*at == '/') {
            spisor_text_add(&check->pointer, "~1");
        } else {
            spisor_text_add_character(&check->pointer, *at);
        }
    }
    return before;
}

static void leave(checker *check, size_t before) {
    spisor_text_cut(&check->pointer, before);
}

static int is_one_of(const cJSON *value, const char *const *allowed) {
    if (!cJSON_IsString(value)) {
        return 0;
    }
    for (size_t index = 0; allowed[index] != NULL; index++) {
        if (strcmp(value->valuestring, allowed[index]) == 0) {
            return 1;
        }
    }
    return 0;
}

/**
 * Whether value is the const, compared without parsing it, so the check allocates nothing.
 *
 * @implNote Every const of the schema is a number or a string with no escape in it, the two shapes this reads.
 */
static int equals_constant(const cJSON *value, runtime_catalog_constant_index index) {
    const char *json = runtime_catalog_schema_constants[index].value;
    size_t length = strlen(json);
    if (json[0] == '"') {
        return cJSON_IsString(value) && strlen(value->valuestring) == length - 2 &&
               strncmp(value->valuestring, json + 1, length - 2) == 0;
    }
    return cJSON_IsNumber(value) && value->valuedouble == strtod(json, NULL);
}

static const cJSON *member_of(const cJSON *object, const char *name) {
    return cJSON_IsObject(object) ? cJSON_GetObjectItemCaseSensitive(object, name) : NULL;
}

/** The first member of names that object lacks, or NULL; a value that is not an object lacks none. */
static const char *first_missing(const cJSON *object, const char *const *names) {
    for (size_t index = 0; cJSON_IsObject(object) && names[index] != NULL; index++) {
        if (member_of(object, names[index]) == NULL) {
            return names[index];
        }
    }
    return NULL;
}

static int has_required(checker *check, const cJSON *object, runtime_catalog_list_index index) {
    const char *missing = first_missing(object, list(index));
    return missing == NULL ? 1 : fail_required(check, missing);
}

static int check_member(checker *check, const cJSON *object, const char *name, value_rule rule) {
    const cJSON *value = member_of(object, name);
    if (value == NULL) {
        return 1;
    }
    size_t before = enter(check, name);
    int valid = rule(check, value);
    leave(check, before);
    return valid;
}

static int check_properties(checker *check, const cJSON *object, const runtime_catalog_property_rule *rules) {
    for (size_t index = 0; rules[index].name != NULL; index++) {
        if (!check_member(check, object, rules[index].name, rules[index].rule)) {
            return 0;
        }
    }
    return 1;
}

/** propertyNames then additionalProperties, each over every key in JavaScript's order. */
static int check_map(checker *check, const cJSON *object, key_rule key_valid, runtime_catalog_pattern_index key_pattern,
                     value_rule value_valid) {
    size_t count;
    const cJSON **members = spisor_json_members_in_javascript_order(object, &count);
    if (members == NULL && count > 0) {
        return fail_out_of_memory(check);
    }
    int valid = 1;
    for (size_t index = 0; valid && key_valid != NULL && index < count; index++) {
        int verdict = key_valid(members[index]->string);
        if (verdict < 0) {
            valid = fail_out_of_memory(check);
        } else if (!verdict) {
            valid = fail_pattern(check, key_pattern, members[index]->string);
        }
    }
    for (size_t index = 0; valid && index < count; index++) {
        size_t before = enter(check, members[index]->string);
        valid = value_valid(check, members[index]);
        leave(check, before);
    }
    spisor_memory_release(members);
    return valid;
}

/** Whether value passes rule, without reporting, as an anyOf branch is tried: OK, REFUSED or OUT_OF_MEMORY. */
static spisor_status passes_quietly(const cJSON *value, value_rule rule) {
    runtime_catalog_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    checker quiet;
    spisor_text_start(&quiet.pointer);
    quiet.refusal = &refusal;
    quiet.status = SPISOR_OK;
    int passes = rule(&quiet, value);
    spisor_text_discard(&quiet.pointer);
    runtime_catalog_free_refusal(&refusal);
    return passes ? SPISOR_OK : quiet.status;
}

static size_t code_point_count(const char *text) {
    size_t count = 0;
    for (const unsigned char *at = (const unsigned char *)text; *at != 0; at++) {
        count += (*at & 0xC0) != 0x80;
    }
    return count;
}

static int check_object(checker *check, const cJSON *value) {
    return cJSON_IsObject(value) ? 1 : fail_type(check, "object");
}

static int check_string(checker *check, const cJSON *value) {
    return cJSON_IsString(value) ? 1 : fail_type(check, "string");
}

static int check_list(checker *check, const cJSON *value, int (*rule)(checker *check, const cJSON *entry)) {
    int index = 0;
    if (!cJSON_IsArray(value)) {
        return fail_type(check, "array");
    }
    for (const cJSON *entry = value->child; entry != NULL; entry = entry->next, index++) {
        char key[24];
        snprintf(key, sizeof key, "%d", index);
        size_t before = enter(check, key);
        int valid = rule(check, entry);
        leave(check, before);
        if (!valid) {
            return 0;
        }
    }
    return 1;
}

static int check_strings(checker *check, const cJSON *value) {
    return check_list(check, value, check_string);
}

static int check_length(checker *check, const cJSON *value, runtime_catalog_bound_index index) {
    if (!check_string(check, value)) {
        return 0;
    }
    return (double)code_point_count(value->valuestring) >= bound(index)
               ? 1
               : fail_bound(check, "must NOT have fewer than %g characters", index, FIX_MIN_LENGTH);
}

static int check_patterned(checker *check, const cJSON *value, key_rule matches, runtime_catalog_pattern_index index) {
    if (!check_string(check, value)) {
        return 0;
    }
    return matches(value->valuestring) ? 1 : fail_pattern(check, index, NULL);
}

static int check_url(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_URL);
}

static int check_install_method(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_INSTALL_METHOD);
}

static int check_application_id(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_APPLICATION_ID);
}

static int check_application_label(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_APPLICATION_LABEL);
}

static int check_env_override(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_ENV_OVERRIDE);
}

static int check_native_env(checker *check, const cJSON *value) {
    return check_length(check, value, MIN_LENGTH_NATIVE_ENV);
}

static int check_binary(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_name, PATTERN_BINARY);
}

static int check_xdg_subdir(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_name, PATTERN_XDG_SUBDIR);
}

static int check_sha256(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_sha256, PATTERN_SHA256);
}

static int check_latest(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_version, PATTERN_LATEST);
}

static int check_candidate(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_candidate, PATTERN_CANDIDATE);
}

static int check_integer(checker *check, const cJSON *value, runtime_catalog_bound_index least) {
    int integer = cJSON_IsNumber(value) && isfinite(value->valuedouble) && floor(value->valuedouble) == value->valuedouble;
    if (!integer) {
        return fail_type(check, "integer");
    }
    return value->valuedouble >= bound(least) ? 1 : fail_bound(check, "must be >= %g", least, FIX_MINIMUM);
}

static int check_size(checker *check, const cJSON *value) {
    return check_integer(check, value, MINIMUM_SIZE);
}

static int check_library_form(checker *check, const cJSON *value) {
    return check_integer(check, value, MINIMUM_LIBRARY_FORM);
}

static int check_kind(checker *check, const cJSON *value) {
    return is_one_of(value, list(ENUM_KIND)) ? 1 : fail(check, "must be equal to one of the allowed values", FIX_ENUM, NULL);
}

static int check_runtime(checker *check, const cJSON *value) {
    return is_one_of(value, list(ENUM_RUNTIME)) ? 1
                                                : fail(check, "must be equal to one of the allowed values", FIX_ENUM, NULL);
}

static int check_language(checker *check, const cJSON *value) {
    return check_patterned(check, value, runtime_catalog_is_language, PATTERN_LANGUAGE);
}

static int check_format(checker *check, const cJSON *value) {
    return equals_constant(value, CONSTANT_FORMAT) ? 1 : fail(check, "must be equal to constant", FIX_CONST, NULL);
}

static const runtime_catalog_property_rule FILE_REFERENCE_PROPERTIES[] = {
    {"url", check_url}, {"sha256", check_sha256}, {"size", check_size}, {NULL, NULL}};

static int check_file_reference(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_FILE_REFERENCE) &&
           check_properties(check, value, FILE_REFERENCE_PROPERTIES);
}

static int check_files(checker *check, const cJSON *value) {
    return check_object(check, value) &&
           check_map(check, value, runtime_catalog_is_file_key, PATTERN_FILE_KEY, check_file_reference);
}

static const runtime_catalog_property_rule PLATFORM_PROPERTIES[] = {{"files", check_files}, {NULL, NULL}};

static int check_platform(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_PLATFORM) &&
           check_properties(check, value, PLATFORM_PROPERTIES);
}

static int check_platforms(checker *check, const cJSON *value) {
    return check_object(check, value) && check_map(check, value, NULL, PATTERN_COUNT, check_platform);
}

static const runtime_catalog_property_rule VERSION_PROPERTIES[] = {
    {"files", check_files}, {"platforms", check_platforms}, {"packages", check_object},
    {RUNTIME_LIBRARY_FORM_MEMBER, check_library_form}, {NULL, NULL}};

static int check_version(checker *check, const cJSON *value) {
    int either = first_missing(value, list(REQUIRED_VERSION_FILES)) == NULL ||
                 first_missing(value, list(REQUIRED_VERSION_PLATFORMS)) == NULL;
    if (!either) {
        return fail(check, "must match a schema in anyOf", FIX_FILES_OR_PLATFORMS, NULL);
    }
    return check_object(check, value) && check_properties(check, value, VERSION_PROPERTIES);
}

static int check_versions(checker *check, const cJSON *value) {
    return check_object(check, value) &&
           check_map(check, value, runtime_catalog_is_version, PATTERN_VERSION_KEY, check_version);
}

static int check_candidates(checker *check, const cJSON *value) {
    if (!cJSON_IsArray(value)) {
        return fail_type(check, "array");
    }
    if ((double)cJSON_GetArraySize(value) < bound(MIN_ITEMS_CANDIDATES)) {
        return fail_bound(check, "must NOT have fewer than %g items", MIN_ITEMS_CANDIDATES, FIX_OTHER);
    }
    int index = 0;
    for (const cJSON *candidate = value->child; candidate != NULL; candidate = candidate->next, index++) {
        char key[24];
        snprintf(key, sizeof key, "%d", index);
        size_t before = enter(check, key);
        int valid = check_candidate(check, candidate);
        leave(check, before);
        if (!valid) {
            return 0;
        }
    }
    return 1;
}

static const runtime_catalog_property_rule HOME_PROPERTIES[] = {{"envOverride", check_env_override},
                                                                {"nativeEnv", check_native_env},
                                                                {"xdgSubdir", check_xdg_subdir},
                                                                {"candidates", check_candidates},
                                                                {NULL, NULL}};

static int check_home(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_HOME) &&
           check_properties(check, value, HOME_PROPERTIES);
}

static const runtime_catalog_property_rule PACKAGE_PROPERTIES[] = {
    {"name", check_string}, {"options", check_object}, {NULL, NULL}};

static int check_package_object(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_PACKAGE) &&
           check_properties(check, value, PACKAGE_PROPERTIES);
}

static int check_package(checker *check, const cJSON *value) {
    spisor_status as_name = passes_quietly(value, check_string);
    spisor_status passes = as_name == SPISOR_REFUSED ? passes_quietly(value, check_package_object) : as_name;
    if (passes == SPISOR_OUT_OF_MEMORY) {
        return fail_out_of_memory(check);
    }
    return passes == SPISOR_OK ? 1 : fail(check, "must match a schema in anyOf", FIX_PACKAGE, NULL);
}

static int check_packages(checker *check, const cJSON *value) {
    return check_object(check, value) &&
           check_map(check, value, runtime_catalog_is_name, PATTERN_PACKAGE_NAME, check_package);
}

static const runtime_catalog_property_rule APPLICATION_PROPERTIES[] = {{"id", check_application_id},
                                                                       {"label", check_application_label},
                                                                       {"binary", check_binary},
                                                                       {"home", check_home},
                                                                       {"packages", check_packages},
                                                                       {NULL, NULL}};

static int check_application(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_APPLICATION) &&
           check_properties(check, value, APPLICATION_PROPERTIES);
}

/**
 * Whether an item rule's if clause holds: an item that is not an object satisfies every object keyword, so
 * its then applies, which is why such an item is refused by a not before its type.
 */
static int application_rule_applies(const cJSON *item) {
    return first_missing(item, list(REQUIRED_APPLICATION_RULE_IF)) == NULL &&
           (!cJSON_IsObject(item) || is_one_of(member_of(item, "kind"), list(ENUM_APPLICATION_RULE_KINDS)));
}

/** Whether a rule whose if clause requires the members if_required and holds kind to the constant kind applies. */
static int kind_rule_applies(const cJSON *item, runtime_catalog_list_index if_required,
                             runtime_catalog_constant_index kind) {
    return first_missing(item, list(if_required)) == NULL &&
           (!cJSON_IsObject(item) || equals_constant(member_of(item, "kind"), kind));
}

static int runtime_rule_applies(const cJSON *item) {
    return kind_rule_applies(item, REQUIRED_RUNTIME_RULE_IF, CONSTANT_RUNTIME_RULE_KIND);
}

/** A rule's then of required members, followed by a not of required members, unless forbidden is LIST_COUNT. */
static int check_kind_rule(checker *check, const cJSON *item, runtime_catalog_list_index required,
                           runtime_catalog_list_index forbidden, const char *fix) {
    if (!has_required(check, item, required)) {
        return 0;
    }
    return forbidden == LIST_COUNT || first_missing(item, list(forbidden)) != NULL
               ? 1
               : fail(check, "must NOT be valid", fix, NULL);
}

static int check_item_rules(checker *check, const cJSON *item) {
    if (application_rule_applies(item) && first_missing(item, list(REQUIRED_APPLICATION_RULE_NOT)) == NULL) {
        return fail(check, "must NOT be valid", FIX_APPLICATION, NULL);
    }
    return (!runtime_rule_applies(item) || has_required(check, item, REQUIRED_RUNTIME_RULE_THEN)) &&
           (!kind_rule_applies(item, REQUIRED_LANGUAGE_HOST_RULE_IF, CONSTANT_LANGUAGE_HOST_RULE_KIND) ||
            check_kind_rule(check, item, REQUIRED_LANGUAGE_HOST_RULE_THEN, LIST_COUNT, NULL)) &&
           (!kind_rule_applies(item, REQUIRED_INTERFACE_RULE_IF, CONSTANT_INTERFACE_RULE_KIND) ||
            check_kind_rule(check, item, REQUIRED_INTERFACE_RULE_THEN, REQUIRED_INTERFACE_RULE_NOT,
                            FIX_INTERFACE_LANGUAGE)) &&
           (!kind_rule_applies(item, REQUIRED_PLUGIN_RULE_IF, CONSTANT_PLUGIN_RULE_KIND) ||
            check_kind_rule(check, item, REQUIRED_PLUGIN_RULE_THEN, REQUIRED_PLUGIN_RULE_NOT, FIX_PLUGIN_RUNTIME));
}

static const runtime_catalog_property_rule READY_PROPERTIES[] = {
    {"action", check_string}, {"id", check_string}, {"label", check_string}, {"said", check_string}, {NULL, NULL}};

static int check_ready_entry(checker *check, const cJSON *value) {
    return check_object(check, value) && has_required(check, value, REQUIRED_READY_ENTRY) &&
           check_properties(check, value, READY_PROPERTIES);
}

static int check_ready(checker *check, const cJSON *value) {
    return check_list(check, value, check_ready_entry);
}

static const runtime_catalog_property_rule ITEM_PROPERTIES[] = {{"kind", check_kind},
                                                                {"versions", check_versions},
                                                                {"latest", check_latest},
                                                                {"application", check_application},
                                                                {"displayName", check_string},
                                                                {"provides", check_strings},
                                                                {"ready", check_ready},
                                                                {"installMethod", check_install_method},
                                                                {"runtime", check_runtime},
                                                                {"language", check_language},
                                                                {NULL, NULL}};

static int check_item(checker *check, const cJSON *value) {
    return check_item_rules(check, value) && check_object(check, value) && has_required(check, value, REQUIRED_ITEM) &&
           check_properties(check, value, ITEM_PROPERTIES);
}

static int check_items(checker *check, const cJSON *value) {
    return check_object(check, value) && check_map(check, value, runtime_catalog_is_item_id, PATTERN_ITEM_ID, check_item);
}

static const runtime_catalog_property_rule ROOT_PROPERTIES[] = {
    {"format", check_format}, {"items", check_items}, {NULL, NULL}};

#define PACKAGE_PROPERTIES_POINTER "/definitions/application/properties/packages/additionalProperties/anyOf/1/properties"

const runtime_catalog_schema_properties runtime_catalog_schema_property_sets[] = {
    {"/properties", ROOT_PROPERTIES},
    {"/definitions/item/properties", ITEM_PROPERTIES},
    {"/definitions/version/properties", VERSION_PROPERTIES},
    {"/definitions/version/properties/platforms/additionalProperties/properties", PLATFORM_PROPERTIES},
    {"/definitions/fileRef/properties", FILE_REFERENCE_PROPERTIES},
    {"/definitions/readyEntry/properties", READY_PROPERTIES},
    {"/definitions/application/properties", APPLICATION_PROPERTIES},
    {"/definitions/application/properties/home/properties", HOME_PROPERTIES},
    {PACKAGE_PROPERTIES_POINTER, PACKAGE_PROPERTIES},
};
const size_t runtime_catalog_schema_property_set_count =
    sizeof runtime_catalog_schema_property_sets / sizeof runtime_catalog_schema_property_sets[0];

spisor_status runtime_catalog_check_schema(const cJSON *document, runtime_catalog_refusal *refusal) {
    checker check;
    spisor_text_start(&check.pointer);
    check.refusal = refusal;
    check.status = SPISOR_OK;
    int valid = check_object(&check, document) && has_required(&check, document, REQUIRED_ROOT) &&
                check_properties(&check, document, ROOT_PROPERTIES);
    int pointed = !check.pointer.failed;
    spisor_text_discard(&check.pointer);
    if (valid && !pointed) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return valid ? SPISOR_OK : check.status;
}
