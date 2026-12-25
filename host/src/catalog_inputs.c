#include <ctype.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "cli/refusal.h"
#include "library_form.h"
#include "refusal_json.h"
#include "allocation.h"
#include "catalog_build.h"
#include "catalog_patterns.h"
#include "text_builder.h"
#include "config_conversion.h"
#include "directory_tree.h"
#include "host_context.h"
#include "import_name.h"
#include "json_members.h"
#include "json_service.h"
#include "loader.h"
#include "native_host.h"
#include "paths.h"
#include "spisor/file.h"
#include "naula/json.h"
#include "spisor/path.h"
#include "host_path.h"
#include "ready_entries.h"

#define PLUGIN_MANIFEST "plugin.json"
#define HOST_MANIFEST "host.json"
#define MODULE_MARKER "package.json"

static char *copy_of(const char *text) {
    return text == NULL ? NULL : spisor_copy_text(text);
}

/** value as JSON.stringify writes it, undefined for none; freed. */
static char *shown(const cJSON *value) {
    char *printed = value == NULL ? NULL : cJSON_PrintUnformatted(value);
    char *copy = copy_of(printed == NULL ? "undefined" : printed);
    cJSON_free(printed);
    return copy;
}

static cJSON *refused(const char *const *parts, size_t count, const char *fix) {
    return cli_refusal(parts, count, fix);
}

static cJSON *read_manifest(const char *path, cJSON **refusal) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    int out_of_memory = 0;
    cJSON *manifest = NULL;
    if (bytes != NULL) {
        out_of_memory = naula_json_parse_keeping_last_value(bytes, length, &manifest, &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    }
    spisor_memory_release(bytes);
    if (outcome == SPISOR_READ_OUT_OF_MEMORY || out_of_memory) {
        return NULL;
    }
    if (manifest == NULL) {
        const char *parts[2] = {path, " could not be read as JSON"};
        *refusal = refused(parts, 2, "write the manifest as a JSON object");
    } else if (!cJSON_IsObject(manifest)) {
        const char *parts[2] = {path, " does not hold a JSON object"};
        *refusal = refused(parts, 2, "write the manifest as a JSON object");
        cJSON_Delete(manifest);
        manifest = NULL;
    }
    return manifest;
}

static int accepts_id(const cJSON *manifest, const char *identity_member, int (*is_acceptable)(const char *), const char *path,
                      cJSON **refusal) {
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(manifest, identity_member);
    if (cJSON_IsString(id) && is_acceptable(id->valuestring)) {
        return 1;
    }
    char *named = shown(id);
    const char *parts[6] = {path, " names the ", identity_member, " ", named, ", which a catalog refuses"};
    const char *fix_parts[3] = {"give the manifest an ", identity_member, " of lowercase words joined by single hyphens or dots, never an id and not a Windows reserved name"};
    char *fix = spisor_joined_text(fix_parts, 3);
    *refusal = fix == NULL ? NULL : refused(parts, 6, fix);
    spisor_memory_release(fix);
    spisor_memory_release(named);
    return 0;
}

static int accepts_version(const cJSON *manifest, const char *path, cJSON **refusal) {
    const cJSON *version = cJSON_GetObjectItemCaseSensitive(manifest, "version");
    if (cJSON_IsString(version) && runtime_catalog_is_version(version->valuestring)) {
        return 1;
    }
    if (version == NULL) {
        const char *parts[2] = {path, " has no version"};
        *refusal = refused(parts, 2, "add a version to the manifest, for example \"version\": \"1.0.0\"");
        return 0;
    }
    char *named = shown(version);
    const char *parts[4] = {path, " names the version ", named, ", which the catalog's version pattern refuses"};
    *refusal = refused(parts, 4, "give the manifest a semver version such as 1.0.0 or 1.0.0-beta.1, with no trailing dot and no empty part");
    spisor_memory_release(named);
    return 0;
}

/** The presence of path, a NULL path being memory that ran out. */
static spisor_file_presence presence_of(const char *path) {
    return path == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(path);
}

/** The manifest file_name in directory, refused unless its identity_member and its version are ones a catalog accepts. */
static cJSON *identified_manifest(const char *directory, const char *file_name, const char *identity_member,
                                  int (*is_acceptable)(const char *), char **path, cJSON **refusal) {
    *path = runtime_joined(directory, file_name);
    spisor_file_presence presence = presence_of(*path);
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        return NULL;
    }
    if (presence != SPISOR_FILE_PRESENT) {
        const char *parts[3] = {directory, " has no ", file_name};
        const char *fix_parts[3] = {"give the directory the ", file_name, " that names its id and version"};
        char *fix = spisor_joined_text(fix_parts, 3);
        *refusal = fix == NULL ? NULL : refused(parts, 3, fix);
        spisor_memory_release(fix);
        return NULL;
    }
    cJSON *manifest = *path == NULL ? NULL : read_manifest(*path, refusal);
    if (manifest != NULL && (!accepts_id(manifest, identity_member, is_acceptable, *path, refusal) || !accepts_version(manifest, *path, refusal))) {
        cJSON_Delete(manifest);
        manifest = NULL;
    }
    return manifest;
}

static const char *base_name(const char *key) {
    const char *slash = strrchr(key, '/');
    return slash == NULL ? key : slash + 1;
}

/** The entry the manifest names, refused unless it is a relative path the bundle's own files would not replace. */
static const char *entry_of(const cJSON *manifest, const char *path, cJSON **refusal) {
    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(manifest, "entry");
    if (!cJSON_IsString(entry) || !runtime_catalog_is_file_key(entry->valuestring)) {
        char *named = shown(entry);
        const char *parts[4] = {path, " names the entry ", named, ", which is not a relative path inside the bundle"};
        *refusal = refused(parts, 4,
                           "name the entry file in the manifest as a relative path with / separators, for example \"entry\": \"index.js\"");
        spisor_memory_release(named);
        return NULL;
    }
    if (host_equals_ignoring_case(entry->valuestring, PLUGIN_MANIFEST) || host_equals_ignoring_case(base_name(entry->valuestring), MODULE_MARKER)) {
        const char *parts[4] = {path, " names the entry ", entry->valuestring,
                                ", which the bundle's own " PLUGIN_MANIFEST " or " MODULE_MARKER " would replace"};
        *refusal = refused(parts, 4, "name a script as the entry, for example \"entry\": \"index.js\"");
        return NULL;
    }
    return entry->valuestring;
}

/** The module marker key a .js entry needs beside it, or NULL when its extension says ESM already or memory runs out. */
static char *module_marker_key(const char *entry) {
    size_t length = strlen(entry);
    if (length < 3 || strcmp(entry + length - 3, ".js") != 0) {
        return NULL;
    }
    const char *slash = strrchr(entry, '/');
    size_t directory = slash == NULL ? 0 : (size_t)(slash - entry) + 1;
    char *key = spisor_memory_allocate(directory + sizeof MODULE_MARKER);
    if (key != NULL) {
        memcpy(key, entry, directory);
        strcpy(key + directory, MODULE_MARKER);
    }
    return key;
}

static int add_file(cJSON *files, const char *key, const char *path) {
    return cJSON_AddStringToObject(files, key, path) != NULL;
}

/** {text: MODULE_MARKER_TEXT} under key, a file the catalog writes itself rather than copies. */
static cJSON *generated_marker(const char *key) {
    cJSON *holder = cJSON_CreateObject();
    cJSON *marker = holder == NULL ? NULL : cJSON_AddObjectToObject(holder, key);
    if (marker == NULL || cJSON_AddStringToObject(marker, HOST_GENERATED_TEXT, MODULE_MARKER_TEXT) == NULL) {
        cJSON_Delete(holder);
        return NULL;
    }
    cJSON_DetachItemViaPointer(holder, marker);
    cJSON_Delete(holder);
    return marker;
}

/** The index among files' members, kept in key order, at which key belongs. */
static int sorted_index(const cJSON *files, const char *key) {
    int index = 0;
    for (const cJSON *file = files->child; file != NULL && strcmp(file->string, key) < 0; file = file->next) {
        index++;
    }
    return index;
}

/**
 * Adds the package.json marking a .js entry as ESM to files, written by the catalog itself and replacing
 * any the bundle holds, in key order when sorted is set and else last; 1 also when entry needs none.
 *
 * @implNote A .js entry sits in the cache with no package.json above it, so without the marker Node would
 * load it as ESM only through syntax detection, which Node 20 before 20.19 lacks.
 */
static int add_module_marker(cJSON *files, const char *entry, int sorted) {
    char *key = module_marker_key(entry);
    if (key == NULL) {
        return 1;
    }
    cJSON *marker = generated_marker(key);
    int added = marker != NULL;
    if (added && cJSON_HasObjectItem(files, key)) {
        added = cJSON_ReplaceItemInObjectCaseSensitive(files, key, marker);
    } else if (added) {
        added = cJSON_InsertItemInArray(files, sorted ? sorted_index(files, key) : cJSON_GetArraySize(files), marker);
    }
    if (!added) {
        cJSON_Delete(marker);
    }
    spisor_memory_release(key);
    return added;
}

static int compare_names(const void *left, const void *right) {
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

/** Adds every file under directory as {key: path}, the key relative with / separators. */
static int add_every_file(cJSON *keys, const char *directory, const char *prefix) {
    runtime_directory_listing listing;
    if (runtime_list_directory(directory, &listing) != SPISOR_OK) {
        return 0;
    }
    int complete = 1;
    for (size_t index = 0; complete && index < listing.count; index++) {
        const runtime_directory_entry *entry = &listing.entries[index];
        char *path = runtime_joined(directory, entry->name);
        char *key = spisor_memory_allocate(strlen(prefix) + strlen(entry->name) + 2);
        complete = path != NULL && key != NULL;
        if (complete) {
            strcpy(key, prefix);
            strcat(key, prefix[0] == 0 ? "" : "/");
            strcat(key, entry->name);
            complete = entry->is_directory ? add_every_file(keys, path, key) : add_file(keys, key, path);
        }
        spisor_memory_release(key);
        spisor_memory_release(path);
    }
    runtime_free_directory_listing(&listing);
    return complete;
}

/** Every file under directory, as {key: path} in the order of the keys. */
static cJSON *every_file(const char *directory) {
    cJSON *found = cJSON_CreateObject();
    if (found == NULL || !add_every_file(found, directory, "")) {
        cJSON_Delete(found);
        return NULL;
    }
    int count = cJSON_GetArraySize(found);
    const char **keys = spisor_memory_allocate_zeroed((size_t)count + 1, sizeof *keys);
    cJSON *files = keys == NULL ? NULL : cJSON_CreateObject();
    int index = 0;
    for (const cJSON *file = files == NULL ? NULL : found->child; file != NULL; file = file->next) {
        keys[index++] = file->string;
    }
    qsort(keys, (size_t)index, sizeof *keys, compare_names);
    for (int at = 0; files != NULL && at < index; at++) {
        if (!add_file(files, keys[at], cJSON_GetObjectItemCaseSensitive(found, keys[at])->valuestring)) {
            cJSON_Delete(files);
            files = NULL;
        }
    }
    spisor_memory_release(keys);
    cJSON_Delete(found);
    return files;
}

static int append(catalog_inputs *inputs, catalog_input *input) {
    if (inputs->count == inputs->capacity) {
        size_t capacity = inputs->capacity == 0 ? 8 : inputs->capacity * 2;
        catalog_input *grown = spisor_memory_reallocate(inputs->items, capacity * sizeof *grown);
        if (grown == NULL) {
            return 0;
        }
        inputs->items = grown;
        inputs->capacity = capacity;
    }
    inputs->items[inputs->count++] = *input;
    return 1;
}

static void free_input(catalog_input *input) {
    spisor_memory_release(input->id);
    spisor_memory_release(input->version);
    spisor_memory_release(input->platform);
    spisor_memory_release(input->install_method);
    spisor_memory_release(input->runtime);
    spisor_memory_release(input->language);
    cJSON_Delete(input->files);
    cJSON_Delete(input->application);
    cJSON_Delete(input->about);
}

/** Fills id, version and the optional members every manifest may carry, then appends input; 0 when memory runs out. */
static int add_input(catalog_inputs *inputs, catalog_input *input, const char *id, const cJSON *manifest,
                     const char *platform) {
    const char *install_method = host_text(manifest, "installMethod");
    input->id = copy_of(id);
    input->version = copy_of(cJSON_GetObjectItemCaseSensitive(manifest, "version")->valuestring);
    input->platform = copy_of(platform);
    input->install_method = install_method == NULL || install_method[0] == 0 ? NULL : copy_of(install_method);
    input->runtime = strcmp(input->kind, "plugin") == 0 ? NULL : copy_of(host_text(manifest, "runtime"));
    input->language = strcmp(input->kind, "plugin") == 0 || strcmp(input->kind, "language-host") == 0
                          ? copy_of(host_text(manifest, "language"))
                          : NULL;
    if (input->id == NULL || input->version == NULL || (platform != NULL && input->platform == NULL) || !append(inputs, input)) {
        free_input(input);
        return 0;
    }
    return 1;
}

/**
 * Whether manifest states this build's library form; a line on stderr says why the bundle at path is left out
 * otherwise.
 */
static int is_of_this_form(const cJSON *manifest, const char *path) {
    const cJSON *form = cJSON_GetObjectItemCaseSensitive(manifest, RUNTIME_LIBRARY_FORM_MEMBER);
    if (cJSON_IsNumber(form) && form->valuedouble == RUNTIME_LIBRARY_FORM) {
        return 1;
    }
    fprintf(stderr, "%s is left out of the catalog: it does not state \"" RUNTIME_LIBRARY_FORM_MEMBER "\": %d\n", path,
            RUNTIME_LIBRARY_FORM);
    return 0;
}

static char *absolute(const char *directory) {
    char *path = host_absolute_path(directory);
    const char *segments[1] = {path};
    char *normalized = path == NULL ? NULL : spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 1);
    spisor_memory_release(path);
    return normalized;
}

static int add_bundled_file(cJSON *files, const char *root, const char *key, cJSON **refusal) {
    char *path = runtime_joined(root, key);
    spisor_file_presence presence = presence_of(path);
    int exists = presence == SPISOR_FILE_PRESENT;
    if (presence != SPISOR_FILE_PRESENT && presence != SPISOR_FILE_OUT_OF_MEMORY) {
        const char *parts[4] = {root, " has no ", key, ", which its " PLUGIN_MANIFEST "'s entry calls for"};
        *refusal = refused(parts, 4, "bundle the plugin into this directory first");
    }
    int added = exists && add_file(files, key, path);
    spisor_memory_release(path);
    return added;
}

/** Whether manifest names its language as a catalog may list it; 0 with *refusal set naming the member otherwise. */
static int names_language(const cJSON *manifest, const char *path, const char *fix, cJSON **refusal) {
    const char *language = host_text(manifest, "language");
    const char *missing[2] = {path, " names no language, which the catalog item it is listed as needs"};
    const char *malformed[4] = {path, " names the language ", language,
                                ", which is no lowercase name of hyphen-joined words other than spisor"};
    if (runtime_catalog_is_language(language)) {
        return 1;
    }
    *refusal = language == NULL ? refused(missing, 2, fix) : refused(malformed, 4, fix);
    return 0;
}

/** {displayName?, provides?, ready?} as the manifest and the files of its actions' `ready` state them, so a plugin can be chosen before it is fetched; NULL out of memory. */
static cJSON *about_of(const cJSON *manifest) {
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(manifest, "displayName");
    const cJSON *provides =
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(manifest, "capabilities"), "provides");
    cJSON *about = cJSON_CreateObject();
    int complete = about != NULL &&
                   (!cJSON_IsString(name) || runtime_add_owned(about, "displayName", cJSON_Duplicate(name, 1))) &&
                   (!runtime_are_setting_choices(provides) || cJSON_GetArraySize(provides) == 0 ||
                    runtime_add_owned(about, "provides", cJSON_Duplicate(provides, 1)));
    cJSON *ready = complete ? runtime_ready_list(manifest) : NULL;
    if (cJSON_GetArraySize(ready) > 0) {
        complete = runtime_add_owned(about, "ready", ready);
    } else {
        complete = complete && ready != NULL;
        cJSON_Delete(ready);
    }
    if (!complete) {
        cJSON_Delete(about);
        return NULL;
    }
    return about;
}

/** Adds the file of each action's `ready`, which was read into the manifest from the bundle's root. */
static int add_ready_files(cJSON *files, const char *root, const cJSON *manifest, cJSON **refusal) {
    const cJSON *action;
    cJSON_ArrayForEach(action, cJSON_GetObjectItemCaseSensitive(manifest, "actions")) {
        const cJSON *ready = cJSON_GetObjectItemCaseSensitive(action, "ready");
        const char *file = cJSON_HasObjectItem(ready, "entries") ? host_text(ready, "file") : NULL;
        if (file != NULL && !cJSON_HasObjectItem(files, file) && !add_bundled_file(files, root, file, refusal)) {
            return 0;
        }
    }
    return 1;
}

/** Whether every file of entries the manifest names could be listed; 0 with *refusal naming one that is wrong. */
static int reads_ready_entries(cJSON *manifest, const char *path, cJSON **refusal) {
    const char *fault = NULL;
    if (!runtime_read_ready_entries(manifest, path)) {
        return 0;
    }
    fault = runtime_ready_fault(manifest);
    if (fault != NULL) {
        *refusal = refused(&fault, 1, "put the file beside plugin.json, or repair it");
    }
    return fault == NULL;
}

int host_read_plugin_directory(catalog_inputs *inputs, const char *directory, cJSON **refusal) {
    char *root = absolute(directory);
    char *path = NULL;
    cJSON *manifest = root == NULL ? NULL : identified_manifest(root, PLUGIN_MANIFEST, "importName", runtime_is_import_name, &path, refusal);
    int named = manifest != NULL &&
                names_language(manifest, path,
                               "give plugin.json \"language\": the weivel implementation that loads the plugin, as "
                               "weivel names it",
                               refusal);
    const char *entry = !named || !reads_ready_entries(manifest, path, refusal) ? NULL : entry_of(manifest, path, refusal);
    catalog_input input = {"plugin", NULL, NULL, NULL, entry == NULL ? NULL : cJSON_CreateObject(), NULL, NULL, NULL,
                           NULL, entry == NULL ? NULL : about_of(manifest), 0};
    int added = input.files != NULL && input.about != NULL && add_bundled_file(input.files, root, entry, refusal) &&
                add_module_marker(input.files, entry, 0) && add_file(input.files, PLUGIN_MANIFEST, path) &&
                add_ready_files(input.files, root, manifest, refusal);
    if (added) {
        added = add_input(inputs, &input, host_text(manifest, "importName"), manifest, NULL);
    } else {
        cJSON_Delete(input.about);
        cJSON_Delete(input.files);
    }
    cJSON_Delete(manifest);
    spisor_memory_release(path);
    spisor_memory_release(root);
    return added;
}

static int check_standard(const cJSON *manifest, const char *path, cJSON **refusal) {
    cJSON *issues = runtime_loader_standard_issues(manifest);
    const cJSON *first = cJSON_GetArrayItem(issues, 0);
    if (issues != NULL && first == NULL) {
        cJSON_Delete(issues);
        return 1;
    }
    const char *parts[5] = {path, " has an invalid loader standard at ", host_text(first, "path"), ": ",
                            host_text(first, "detail")};
    const char *fix = host_text(first, "fix");
    *refusal = first == NULL ? NULL : refused(parts, 5, fix == NULL ? "correct the standard" : fix);
    cJSON_Delete(issues);
    return 0;
}

/** A loader holds only its host.json, refused naming whatever else it holds. */
static int only_the_manifest(const cJSON *files, const char *root, cJSON **refusal) {
    spisor_text beside;
    spisor_text_start(&beside);
    int others = 0;
    for (const cJSON *file = files->child; file != NULL; file = file->next) {
        if (strcmp(file->string, HOST_MANIFEST) != 0) {
            spisor_text_add(&beside, others++ == 0 ? "" : ", ");
            spisor_text_add(&beside, file->string);
        }
    }
    char *listed = spisor_text_finish(&beside);
    if (others > 0) {
        const char *parts[4] = {root, " is a loader bundle, which holds only " HOST_MANIFEST ", but it also holds ",
                                listed == NULL ? "" : listed, ""};
        *refusal = refused(parts, 4, "stage the loader with stage-bundle loader <directory> <standard.json>");
    }
    spisor_memory_release(listed);
    return others == 0;
}

static int names_runtime(const cJSON *manifest, const char *path, cJSON **refusal) {
    if (host_text(manifest, "runtime") != NULL) {
        return 1;
    }
    const char *parts[2] = {path, " names no runtime, which a host's catalog item needs"};
    *refusal = refused(parts, 2, "give host.json \"runtime\": \"native\", \"javascript\" or \"jvm\"");
    return 0;
}

/** The catalog kind host.json names, `host` when it names none; NULL with *refusal set for any other. */
static const char *host_kind(const cJSON *manifest, const char *path, cJSON **refusal) {
    static const char *const KINDS[3] = {"host", "language-host", "interface"};
    const char *named = host_text(manifest, "kind");
    for (size_t index = 0; index < 3; index++) {
        if (named == NULL || strcmp(named, KINDS[index]) == 0) {
            return KINDS[named == NULL ? 0 : index];
        }
    }
    const char *parts[3] = {path, " names the kind ", named};
    *refusal = refused(parts, 3, "give host.json \"kind\": \"host\", \"language-host\" or \"interface\", or leave "
                                 "it out for a host");
    return NULL;
}

/**
 * Whether host.json fits its kind: a language-host names its language and is called `<language>-host`, an interface
 * names no language; 0 with *refusal set otherwise.
 */
static int fits_kind(const cJSON *manifest, const char *path, const char *kind, cJSON **refusal) {
    const char *language = host_text(manifest, "language");
    const char *id = host_text(manifest, "id");
    size_t length = language == NULL ? 0 : strlen(language);
    if (strcmp(kind, "language-host") == 0) {
        if (!names_language(manifest, path, "give a language-host's host.json \"language\": the language it hosts",
                            refusal)) {
            return 0;
        }
        if (strncmp(id, language, length) != 0 || strcmp(id + length, "-host") != 0) {
            const char *parts[6] = {path, " hosts ", language, ", so its id must be ", language, "-host"};
            *refusal = refused(parts, 6, "name a language-host for the language it hosts followed by -host");
            return 0;
        }
    }
    if (strcmp(kind, "interface") == 0 && language != NULL) {
        const char *parts[2] = {path, " is an interface, which hosts no plugin and names no language"};
        *refusal = refused(parts, 2, "remove language from the interface's host.json");
        return 0;
    }
    return 1;
}

/** Whether every item of kind is a library or loads one, and so states a library form. */
static int has_library_form(const char *kind) {
    return strcmp(kind, "library") == 0 || strcmp(kind, "language-host") == 0 || strcmp(kind, "interface") == 0;
}

/** add_input for a bundle that may be left out for its library form, which is no failure. */
static int add_of_this_form(catalog_inputs *inputs, catalog_input *input, const char *id, const cJSON *manifest,
                            const char *path, const char *platform) {
    input->states_library_form = input->states_library_form || has_library_form(input->kind);
    if (input->states_library_form && !is_of_this_form(manifest, path)) {
        free_input(input);
        return 1;
    }
    return add_input(inputs, input, id, manifest, platform);
}

/** {displayName}, what a native host is called, so it can be chosen before it is fetched; NULL out of memory. */
static cJSON *about_native_host(const cJSON *manifest) {
    cJSON *about = cJSON_CreateObject();
    if (about != NULL && !runtime_json_add_text(about, "displayName", host_text(manifest, "label"))) {
        cJSON_Delete(about);
        return NULL;
    }
    return about;
}

int host_read_host_directory(catalog_inputs *inputs, const char *directory, const char *platform, cJSON **refusal) {
    char *root = absolute(directory);
    char *path = NULL;
    cJSON *manifest = root == NULL ? NULL : identified_manifest(root, HOST_MANIFEST, "id", runtime_catalog_is_item_name, &path, refusal);
    const char *kind = manifest == NULL ? NULL : host_kind(manifest, path, refusal);
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(manifest, "application");
    const char *entry = kind == NULL || application != NULL ? NULL : entry_of(manifest, path, refusal);
    int is_native = kind != NULL && strcmp(kind, "host") == 0 && application == NULL &&
                    runtime_describes_native_host(manifest);
    int checked = kind != NULL && names_runtime(manifest, path, refusal) && fits_kind(manifest, path, kind, refusal) &&
                  (application == NULL ? entry != NULL : check_standard(manifest, path, refusal)) &&
                  (!is_native || runtime_is_native_host(path, manifest, refusal));
    catalog_input input = {.kind = kind, .files = checked ? every_file(root) : NULL, .states_library_form = is_native};
    int added = input.files != NULL && (application == NULL ? add_module_marker(input.files, entry, 1)
                                                            : only_the_manifest(input.files, root, refusal));
    if (added && application != NULL) {
        input.application = cJSON_Duplicate(application, 1);
        added = input.application != NULL;
    }
    if (added && is_native) {
        input.about = about_native_host(manifest);
        added = input.about != NULL;
    }
    if (added) {
        added = add_of_this_form(inputs, &input, host_text(manifest, "id"), manifest, path, platform);
    } else {
        cJSON_Delete(input.files);
        cJSON_Delete(input.application);
    }
    cJSON_Delete(manifest);
    spisor_memory_release(path);
    spisor_memory_release(root);
    return added;
}

int host_read_library_directory(catalog_inputs *inputs, const char *id, const char *directory, const char *platform,
                                cJSON **refusal) {
    char *root = absolute(directory);
    char *path = root == NULL ? NULL : runtime_joined(root, "library.json");
    if (path != NULL && presence_of(path) == SPISOR_FILE_MISSING) {
        const char *parts[2] = {root, " has no library.json"};
        *refusal = refused(parts, 2, "give the library directory a library.json naming its version and its libraryForm");
    }
    cJSON *manifest = path == NULL || *refusal != NULL ? NULL : read_manifest(path, refusal);
    int versioned = manifest != NULL && accepts_version(manifest, path, refusal);
    catalog_input input = {.kind = "library", .files = versioned ? every_file(root) : NULL};
    int added = input.files != NULL;
    if (added) {
        cJSON_DeleteItemFromObjectCaseSensitive(manifest, "installMethod");
        cJSON_DeleteItemFromObjectCaseSensitive(manifest, "runtime");
        added = add_of_this_form(inputs, &input, id, manifest, path, platform);
    }
    cJSON_Delete(manifest);
    spisor_memory_release(path);
    spisor_memory_release(root);
    return added;
}

void host_free_catalog_inputs(catalog_inputs *inputs) {
    for (size_t index = 0; index < inputs->count; index++) {
        free_input(&inputs->items[index]);
    }
    spisor_memory_release(inputs->items);
    memset(inputs, 0, sizeof *inputs);
}
