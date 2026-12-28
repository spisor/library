#include "native_host.h"

#include <string.h>

#include "allocation.h"
#include "catalog_patterns.h"
#include "executable_path.h"
#include "host_path.h"
#include "json_members.h"
#include "json_service.h"
#include "library_form.h"
#include "node_json_file.h"
#include "refusal_json.h"
#include "spisor/path.h"

#define STAGING_FIX "stage the host with stage-bundle native-host, which writes that member"
#define INSTALL_FIX "install it again from a catalog that lists the host it names"

/** Whether value may stand there: 1 or 0, and -1 when memory runs out. */
typedef int (*value_check)(const cJSON *value);

typedef struct manifest_member {
    const char *name;
    value_check is_fitting;
    const char *fault;
    const char *fix;
} manifest_member;

static const cJSON *member_of(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_same_text(const cJSON *value, const char *expected) {
    return cJSON_IsString(value) && strcmp(value->valuestring, expected) == 0;
}

static int is_host_kind(const cJSON *value) {
    return is_same_text(value, "host");
}

static int is_native_runtime(const cJSON *value) {
    return is_same_text(value, "native");
}

static int is_file_key(const cJSON *value) {
    return cJSON_IsString(value) && runtime_catalog_is_file_key(value->valuestring);
}

static int is_item_name(const cJSON *value) {
    return cJSON_IsString(value) && runtime_catalog_is_item_name(value->valuestring);
}

static int is_version(const cJSON *value) {
    return cJSON_IsString(value) && runtime_catalog_is_version(value->valuestring);
}

static int is_plugin_id(const cJSON *value) {
    return cJSON_IsString(value) ? runtime_catalog_is_item_id(value->valuestring) : 0;
}

static int is_command_name(const cJSON *value) {
    return cJSON_IsString(value) && runtime_catalog_is_name(value->valuestring);
}

static int stands_before(const cJSON *values, const cJSON *value) {
    for (const cJSON *earlier = values->child; earlier != value; earlier = earlier->next) {
        if (strcmp(earlier->valuestring, value->valuestring) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_list_of(const cJSON *values, value_check is_fitting) {
    const cJSON *value;
    if (!cJSON_IsArray(values)) {
        return 0;
    }
    cJSON_ArrayForEach(value, values) {
        int fits = is_fitting(value);
        if (fits != 1 || stands_before(values, value)) {
            return fits < 0 ? -1 : 0;
        }
    }
    return 1;
}

static int are_command_names(const cJSON *value) {
    return is_list_of(value, is_command_name);
}

static int are_plugin_ids(const cJSON *value) {
    return is_list_of(value, is_plugin_id);
}

static int are_library_names(const cJSON *value) {
    return is_list_of(value, is_item_name);
}

static const manifest_member REQUIRED_MEMBERS[] = {
    {"id", is_item_name, "is no name a catalog can list",
     "write it in lowercase words joined by single hyphens or dots"},
    {"version", is_version, "is no version a catalog can list", "write it as <major>.<minor>.<patch>"},
    {"label", runtime_json_is_nonempty_text, "is no text", "write what the user knows the host by"},
};

static const manifest_member OPTIONAL_MEMBERS[] = {
    {"closing", runtime_json_is_nonempty_text, "is no text",
     "write what the user has to do before an install may replace the host"},
    {"servesInside", cJSON_IsBool, "is neither true nor false", "write true or false, or leave it out"},
    {"commands", are_command_names, "is no list of names a file has everywhere",
     "list each once, a letter or digit followed by letters, digits, \".\", \"_\" or \"-\", at most 64 characters"},
    {"frontDoor", is_plugin_id, "is no plugin", "write the id of one plugin, or leave it out"},
    {"requires", are_plugin_ids, "is no list of plugins", "list the ids of plugins, each once"},
    {"libraries", are_library_names, "is no list of libraries", "list the names of libraries, each once"},
    {"pages", is_item_name, "is no library", "write the name of one library, or leave it out"},
};

static const manifest_member STAGED_MEMBERS[] = {
    {"kind", is_host_kind, "is not host", STAGING_FIX},
    {RUNTIME_LIBRARY_FORM_MEMBER, cJSON_IsNumber, "is no number", STAGING_FIX},
    {"runtime", is_native_runtime, "is not native", STAGING_FIX},
    {"entry", is_file_key, "is no path inside the bundle", STAGING_FIX},
};

#define COUNT_OF(members) (sizeof members / sizeof members[0])

static int is_among(const manifest_member *members, size_t count, const char *name) {
    for (size_t index = 0; index < count; index++) {
        if (strcmp(members[index].name, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int refuse_member(cJSON **refusal, const char *file, const char *name, const char *fault, const char *fix) {
    const char *parts[5] = {file, " is no native host's: ", name, " ", fault};
    *refusal = spisor_refusal_json(parts, 5, fix);
    return 0;
}

static int has_known_members(const char *file, const cJSON *manifest, cJSON **refusal) {
    const cJSON *value;
    cJSON_ArrayForEach(value, manifest) {
        if (!is_among(REQUIRED_MEMBERS, COUNT_OF(REQUIRED_MEMBERS), value->string) &&
            !is_among(OPTIONAL_MEMBERS, COUNT_OF(OPTIONAL_MEMBERS), value->string) &&
            !is_among(STAGED_MEMBERS, COUNT_OF(STAGED_MEMBERS), value->string)) {
            const char *parts[4] = {file, " names ", value->string, ", which no native host has"};
            *refusal = spisor_refusal_json(parts, 4, "take it out, or write it as a native host's host.json names it");
            return 0;
        }
    }
    return 1;
}

/** Whether each of members fits where manifest names it, and, when all are required, is named. */
static int fits_members(const char *file, const cJSON *manifest, const manifest_member *members, size_t count,
                        int all_required, cJSON **refusal) {
    for (size_t index = 0; index < count; index++) {
        const cJSON *value = member_of(manifest, members[index].name);
        int fits = value == NULL ? !all_required : members[index].is_fitting(value);
        if (fits != 1) {
            return fits < 0 ? 0 : refuse_member(refusal, file, members[index].name, members[index].fault,
                                                members[index].fix);
        }
    }
    return 1;
}

/** Whether the id manifest names as single stands in its list not once more; 0 with *refusal set otherwise. */
static int is_named_once(const char *file, const cJSON *manifest, const char *single, const char *list,
                         cJSON **refusal) {
    const char *id = runtime_json_text(manifest, single);
    const cJSON *listed;
    cJSON_ArrayForEach(listed, member_of(manifest, list)) {
        if (id != NULL && strcmp(listed->valuestring, id) == 0) {
            const char *parts[7] = {file, " names ", id, " in ", single, " and again in ", list};
            const char *fix_parts[2] = {"take it out of ", list};
            char *fix = spisor_joined_text(fix_parts, 2);
            *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 7, fix);
            spisor_memory_release(fix);
            return 0;
        }
    }
    return 1;
}

int runtime_describes_native_host(const cJSON *manifest) {
    const cJSON *value;
    cJSON_ArrayForEach(value, manifest) {
        if (strcmp(value->string, "label") == 0 ||
            is_among(OPTIONAL_MEMBERS, COUNT_OF(OPTIONAL_MEMBERS), value->string)) {
            return 1;
        }
    }
    return 0;
}

int runtime_is_native_host(const char *file, const cJSON *manifest, cJSON **refusal) {
    *refusal = NULL;
    return has_known_members(file, manifest, refusal) &&
           fits_members(file, manifest, REQUIRED_MEMBERS, COUNT_OF(REQUIRED_MEMBERS), 1, refusal) &&
           fits_members(file, manifest, OPTIONAL_MEMBERS, COUNT_OF(OPTIONAL_MEMBERS), 0, refusal) &&
           is_named_once(file, manifest, "frontDoor", "requires", refusal) &&
           is_named_once(file, manifest, "pages", "libraries", refusal);
}

static int is_installed_as(const char *file, const cJSON *manifest, const char *name, const char *expected,
                           cJSON **refusal) {
    return is_same_text(member_of(manifest, name), expected) ||
           refuse_member(refusal, file, name, "is not the one it is installed as", INSTALL_FIX);
}

static int is_staged_host(const char *file, const cJSON *manifest, const char *id, const char *version,
                          cJSON **refusal) {
    return runtime_is_native_host(file, manifest, refusal) &&
           fits_members(file, manifest, STAGED_MEMBERS, COUNT_OF(STAGED_MEMBERS), 1, refusal) &&
           is_installed_as(file, manifest, "id", id, refusal) &&
           is_installed_as(file, manifest, "version", version, refusal);
}

/** The JSON object file holds; NULL with *refusal set, or with it NULL when memory runs out. */
static cJSON *read_object(const char *file, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *manifest = runtime_read_node_json(file, &out_of_memory);
    if (cJSON_IsObject(manifest)) {
        return manifest;
    }
    const char *parts[2] = {file, " could not be read as a JSON object"};
    *refusal = out_of_memory ? NULL : spisor_refusal_json(parts, 2, INSTALL_FIX);
    cJSON_Delete(manifest);
    return NULL;
}

int runtime_is_native_host_installed(const char *cache, const char *id, const char *version, int *out_of_memory) {
    const char *segments[5] = {cache, "bundles", id, version, "host.json"};
    char *file = version == NULL ? NULL : runtime_joined_segments(segments, 5);
    *out_of_memory = version != NULL && file == NULL;
    cJSON *manifest = file == NULL ? NULL : runtime_read_node_json(file, out_of_memory);
    int is_native = runtime_describes_native_host(manifest);
    cJSON_Delete(manifest);
    spisor_memory_release(file);
    return is_native;
}

#define FOLDERLESS_MESSAGE "this program belongs to an install, and the call names none of its folders"
#define FOLDERLESS_FIX "pass the portable, state and cache folders register was started with"

/** The host.json of the bundle this executable lies in at <bundle>/<platform>/<program>, freed. */
static cJSON *own_manifest(int *out_of_memory) {
    char *executable = spisor_own_executable(out_of_memory);
    const char *segments[4] = {executable, "..", "..", "host.json"};
    char *file = executable == NULL ? NULL : spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 4);
    *out_of_memory = *out_of_memory || (executable != NULL && file == NULL);
    cJSON *manifest = file == NULL ? NULL : runtime_read_node_json(file, out_of_memory);
    spisor_memory_release(file);
    spisor_memory_release(executable);
    return manifest;
}

int runtime_may_name_no_folders(const char *id, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *manifest = own_manifest(&out_of_memory);
    const char *own_id = runtime_json_text(manifest, "id");
    int is_native = own_id != NULL && strcmp(own_id, id) == 0 && runtime_describes_native_host(manifest);
    *refusal = is_native ? runtime_refusal(FOLDERLESS_MESSAGE, FOLDERLESS_FIX) : NULL;
    cJSON_Delete(manifest);
    return !is_native && !out_of_memory;
}

cJSON *runtime_native_host(const char *cache, const char *id, const char *version, cJSON **refusal) {
    const char *segments[5] = {cache, "bundles", id, version, "host.json"};
    char *file = runtime_joined_segments(segments, 5);
    *refusal = NULL;
    cJSON *manifest = file == NULL ? NULL : read_object(file, refusal);
    if (manifest != NULL && !is_staged_host(file, manifest, id, version, refusal)) {
        cJSON_Delete(manifest);
        manifest = NULL;
    }
    spisor_memory_release(file);
    return manifest;
}
