#ifndef RUNTIME_TEST_INSTALL_FIXTURE_H
#define RUNTIME_TEST_INSTALL_FIXTURE_H

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#include <wchar.h>
#include <windows.h>

#include "spisor/allocation.h"
#define fixture_process_id() _getpid()
#else
#include <unistd.h>
#define fixture_process_id() getpid()
#endif

#include "cache_call.h"
#include "catalog.h"
#include "catalog_call.h"
#include "catalog_service_call.h"
#include "catalog_url.h"
#include "check.h"
#include "config.h"
#include "directory_tree.h"
#include "install_call.h"
#include "install_ecosystem.h"
#include "download/sha256.h"
#include "paths.h"
#include "platform_key.h"
#include "runnable.h"
#include "scratch_directory.h"
#include "sha256_file.h"
#include "spisor/file.h"
#include "json_of.h"
#include "spisor/path.h"
#include "host_path.h"
#include "library_form.h"

/** One test's places, all under its own scratch folder. */
typedef struct install_base {
    char root[1024];
    char *portable;
    char *state;
    char *cache;
    char *user;
    char *path;
    char *entries;
    char *catalog;
    cJSON *items;
} install_base;

static inline void write_file(const char *path, const char *content) {
    char *parent = runtime_joined(path, "..");
    CHECK(spisor_make_directories(parent) == SPISOR_OK);
    spisor_memory_release(parent);
    CHECK(spisor_replace_file(path, (const uint8_t *)content, strlen(content)) == SPISOR_OK);
}

static inline void write_in(const char *base, const char *rest, const char *content) {
    char *path = runtime_joined(base, rest);
    write_file(path, content);
    spisor_memory_release(path);
}

static inline int exists_in(const char *base, const char *rest) {
    char *path = runtime_joined(base, rest);
    int exists = spisor_probe_file(path) == SPISOR_FILE_PRESENT;
    spisor_memory_release(path);
    return exists;
}

static inline char *text_in(const char *base, const char *rest) {
    char *path = runtime_joined(base, rest);
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    spisor_memory_release(path);
    char *text = bytes == NULL ? NULL : spisor_memory_allocate(length + 1);
    if (text != NULL) {
        memcpy(text, bytes, length);
        text[length] = 0;
    }
    spisor_memory_release(bytes);
    return text;
}

static inline cJSON *json_in(const char *base, const char *rest) {
    char *text = text_in(base, rest);
    cJSON *tree = text == NULL ? NULL : json_of((const uint8_t *)text, strlen(text));
    spisor_memory_release(text);
    return tree;
}

static inline void expect_json(const cJSON *actual, const char *expected_json, const char *label) {
    cJSON *expected = parsed(expected_json);
    if (actual == NULL || !cJSON_Compare(actual, expected, 1)) {
        char *printed = actual == NULL ? NULL : cJSON_PrintUnformatted(actual);
        fprintf(stderr, "%s: expected %s, got %s\n", label, expected_json, printed == NULL ? "(none)" : printed);
        cJSON_free(printed);
        check_failures++;
    }
    cJSON_Delete(expected);
}

static inline void start_install_base(install_base *base, const char *suite, const char *label) {
    snprintf(base->root, sizeof base->root, "%s/%s-%d-%s", RUNTIME_SCRATCH_PATH, suite, (int)fixture_process_id(), label);
    start_empty_directory(base->root);
    base->portable = runtime_joined(base->root, "portable");
    base->state = runtime_joined(base->root, "state");
    base->cache = runtime_joined(base->root, "cache");
    base->user = runtime_joined(base->root, "user");
    base->path = runtime_joined(base->root, "path");
    base->entries = runtime_joined(base->root, "path-entries");
    base->catalog = runtime_joined(base->root, "catalog");
    CHECK(spisor_make_directories(base->user) == SPISOR_OK && spisor_make_directories(base->path) == SPISOR_OK);
    CHECK(spisor_make_directories(base->entries) == SPISOR_OK);
    write_in(base->user, ".profile", "# profile\n");
    base->items = cJSON_CreateObject();
}

static inline void finish_install_base(install_base *base) {
    cJSON_Delete(base->items);
    CHECK(runtime_remove_tree(base->root) == SPISOR_OK);
    spisor_memory_release(base->portable);
    spisor_memory_release(base->state);
    spisor_memory_release(base->cache);
    spisor_memory_release(base->user);
    spisor_memory_release(base->path);
    spisor_memory_release(base->entries);
    spisor_memory_release(base->catalog);
}

static inline cJSON *places_of(const install_base *base) {
    cJSON *places = cJSON_CreateObject();
    cJSON_AddStringToObject(places, "portable", base->portable);
    cJSON_AddStringToObject(places, "state", base->state);
    cJSON_AddStringToObject(places, "cache", base->cache);
    return places;
}

static inline cJSON *environment_with_path(const install_base *base, const char *path) {
    cJSON *environment = cJSON_CreateObject();
    cJSON_AddStringToObject(environment, "PATH", path);
    cJSON_AddStringToObject(environment, "HOME", base->user);
    cJSON_AddStringToObject(environment, "USERPROFILE", base->user);
    cJSON_AddStringToObject(environment, "SHELL", "/bin/sh");
    cJSON_AddStringToObject(environment, "SPISOR_PATH_ENTRIES", base->entries);
    return environment;
}

static inline cJSON *environment_of(const install_base *base) {
    return environment_with_path(base, base->path);
}

static inline void sha256_of_text(const char *text, char out[DOWNLOAD_SHA256_HEX_SIZE]) {
    download_sha256 hash;
    download_sha256_start(&hash);
    download_sha256_add(&hash, (const uint8_t *)text, strlen(text));
    download_sha256_hex(&hash, out);
}

/** A FileRef to catalog/files/<id>/<version>/<name> holding content. */
static inline cJSON *served_reference(install_base *base, const char *id, const char *version, const char *name,
                                      const char *content) {
    char rest[512];
    snprintf(rest, sizeof rest, "files/%s/%s/%s", id, version, name);
    char *path = runtime_joined(base->catalog, rest);
    write_file(path, content);
    char *url = NULL;
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, path, &url);
    spisor_memory_release(path);
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
    sha256_of_text(content, sha256);
    cJSON *reference = cJSON_CreateObject();
    cJSON_AddStringToObject(reference, "url", url);
    spisor_memory_release(url);
    cJSON_AddStringToObject(reference, "sha256", sha256);
    cJSON_AddNumberToObject(reference, "size", (double)strlen(content));
    return reference;
}

/**
 * The catalog item id, made with kind and, the first time, its runtime or for a plugin its language (NULL for none),
 * latest moved to latest.
 */
static inline cJSON *catalog_item(install_base *base, const char *id, const char *kind, const char *runtime,
                                  const char *latest) {
    cJSON *item = cJSON_GetObjectItemCaseSensitive(base->items, id);
    if (item == NULL) {
        item = cJSON_AddObjectToObject(base->items, id);
        cJSON_AddStringToObject(item, "kind", kind);
        if (runtime != NULL) {
            cJSON_AddStringToObject(item, strcmp(kind, "plugin") == 0 ? "language" : "runtime", runtime);
        }
        cJSON_AddStringToObject(item, "latest", latest);
        cJSON_AddObjectToObject(item, "versions");
    }
    cJSON_ReplaceItemInObjectCaseSensitive(item, "latest", cJSON_CreateString(latest));
    return item;
}

/** States form at a version of a library, or of a program loading one, and nothing at any other item's. */
static inline void state_library_form(const cJSON *item, cJSON *version, int form) {
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item, "kind"));
    if (strcmp(kind, "plugin") != 0 && strcmp(kind, "host") != 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(version, RUNTIME_LIBRARY_FORM_MEMBER);
        cJSON_AddNumberToObject(version, RUNTIME_LIBRARY_FORM_MEMBER, form);
    }
}

/** Adds version to what item lists, stating the library form where the item's kind has one. */
static inline cJSON *add_version(cJSON *item, const char *version) {
    cJSON *entry = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    state_library_form(item, entry, RUNTIME_LIBRARY_FORM);
    return entry;
}

/** Lists version of id with one file name holding content, for every platform, or for this one when platform_only. */
static inline void list_file(install_base *base, cJSON *item, const char *id, const char *version, const char *name,
                             const char *content, int platform_only) {
    cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    cJSON *entry = add_version(item, version);
    cJSON *files = cJSON_CreateObject();
    cJSON_AddItemToObject(files, name, served_reference(base, id, version, name, content));
    if (platform_only) {
        cJSON *platform = cJSON_AddObjectToObject(cJSON_AddObjectToObject(entry, "platforms"), runtime_platform_key());
        cJSON_AddItemToObject(platform, "files", files);
    } else {
        cJSON_AddItemToObject(entry, "files", files);
    }
}

/** A plugin written in language, which the catalog lists its language-host item beside when it is to install. */
static inline void list_plugin(install_base *base, const char *id, const char *version, const char *language) {
    char content[256];
    snprintf(content, sizeof content, "{\"id\": \"%s\", \"version\": \"%s\", \"language\": \"%s\"}", id,
             version, language);
    list_file(base, catalog_item(base, id, "plugin", language, version), id, version, "plugin.json", content, 0);
}

/** The language-host item `<language>-host` started under runtime, its bundle's host.json the one given. */
static inline void list_language_host(install_base *base, const char *language, const char *runtime,
                                      const char *version, const char *host_json) {
    char id[128];
    snprintf(id, sizeof id, "%s-host", language);
    cJSON *item = catalog_item(base, id, "language-host", runtime, version);
    if (!cJSON_HasObjectItem(item, "language")) {
        cJSON_AddStringToObject(item, "language", language);
    }
    list_file(base, item, id, version, "host.json", host_json, 0);
}

/** A plugin built for another platform only, which this machine cannot install. */
static inline void list_foreign_plugin(install_base *base, const char *id, const char *version) {
    cJSON *item = catalog_item(base, id, "plugin", "fixture-one", version);
    cJSON *entry = cJSON_AddObjectToObject(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    cJSON *platform = cJSON_AddObjectToObject(cJSON_AddObjectToObject(entry, "platforms"), "aix-ppc64");
    cJSON *files = cJSON_AddObjectToObject(platform, "files");
    cJSON_AddItemToObject(files, "plugin.json", served_reference(base, id, version, "plugin.json", "{}"));
}

static inline void list_library(install_base *base, const char *id, const char *version) {
    list_file(base, catalog_item(base, id, "library", NULL, version), id, version, "library.bin", id, 1);
}

/** The libraries every install takes, whatever is asked for. */
static inline void list_own_libraries(install_base *base, const char *version) {
    list_library(base, "runtime", version);
    list_library(base, "forebay-library", version);
}

static inline void list_host(install_base *base, const char *id, const char *version, const char *runtime,
                             const char *host_json) {
    list_file(base, catalog_item(base, id, "host", runtime, version), id, version, "host.json",
              host_json == NULL ? "{}" : host_json, 0);
}

/** The folder Node's archive of version unpacks into on this platform, node-v<version>-<os>-<arch>, win32 as win. */
static inline void node_archive_stem(const char *version, char *stem, size_t size) {
    const char *platform = runtime_platform_key();
    int windows = strncmp(platform, "win32-", 6) == 0;
    snprintf(stem, size, "node-v%s-%s%s", version, windows ? "win-" : "", windows ? platform + 6 : platform);
}

/** typescript-host's host.json pinning Node pinned at minimum, this platform's build at url with sha256 (freed). */
static inline char *typescript_host_json(const char *pinned, const char *minimum, const char *url, const char *sha256) {
    cJSON *manifest = cJSON_CreateObject();
    cJSON_AddStringToObject(manifest, "kind", "language-host");
    cJSON_AddStringToObject(manifest, "id", "typescript-host");
    cJSON_AddStringToObject(manifest, "language", "typescript");
    cJSON_AddStringToObject(manifest, "runtime", "javascript");
    cJSON_AddStringToObject(manifest, "entry", "weivel-host.mjs");
    cJSON *node = cJSON_AddObjectToObject(manifest, "node");
    cJSON_AddStringToObject(node, "pinned", pinned);
    cJSON_AddStringToObject(node, "minimum", minimum);
    cJSON *build = cJSON_AddObjectToObject(cJSON_AddObjectToObject(node, "builds"), runtime_platform_key());
    cJSON_AddStringToObject(build, "url", url);
    cJSON_AddStringToObject(build, "sha256", sha256);
    char *printed = cJSON_PrintUnformatted(manifest);
    char *text = spisor_memory_allocate(strlen(printed) + 1);
    strcpy(text, printed);
    cJSON_free(printed);
    cJSON_Delete(manifest);
    return text;
}

/** The application JSON of id, found as binary, at home candidate ~/homes/<id>, under package mapping packages_json. */
/** An entry running the loader's hook through the boot stub, with one settings member the removal takes back. */
#define HOOK_ENTRY_JSON                                                                                              \
    "{\"runsInProcess\": false, \"directories\": [\"{{entryRoot}}\", \"{{entryRoot}}/hooks\", \"{{home}}\"], " \
    "\"files\": [{\"path\": \"{{entryRoot}}/hooks/hooks.json\", \"json\": {\"hooks\": {\"SessionStart\": [{\"hooks\": " \
    "[{\"type\": \"command\", \"command\": \"{{boot}}\", \"args\": [\"{{bootedHost}}\", \"hook\", \"{{loaderId}}\", "  \
    "\"session-start\"], \"timeout\": 30}]}]}}}], "                                                                     \
    "\"settings\": [{\"file\": \"{{home}}/settings.json\", \"key\": [\"enabledPlugins\", \"spisor@spisor\"], \"value\": true}]}"

static inline cJSON *application_json(const char *id, const char *binary, const char *packages_json) {
    char text[1024];
    snprintf(text, sizeof text,
             "{\"id\": \"%s\", \"label\": \"%s\", \"binary\": \"%s\", \"home\": {\"candidates\": [\"~/homes/%s\"]}, "
             "\"packages\": %s}",
             id, id, binary, id, packages_json);
    return parsed(text);
}

static inline cJSON *application_with_hook_entry(const char *id, const char *binary, const char *packages_json) {
    cJSON *application = application_json(id, binary, packages_json);
    cJSON_AddItemToObject(application, "entry", parsed(HOOK_ENTRY_JSON));
    return application;
}

/**
 * The native host id at version for this platform, called label: its host.json alone, naming members beside what every
 * native host's does.
 */
static inline void list_native_manifest(install_base *base, const char *id, const char *version, const char *label,
                                        const char *members) {
    char manifest[2048];
    int written = snprintf(manifest, sizeof manifest,
                           "{\"kind\": \"host\", \"id\": \"%s\", \"version\": \"%s\", \"libraryForm\": %d, "
                           "\"runtime\": \"native\", \"entry\": \"%s/%s\", \"label\": \"%s\"%s%s}",
                           id, version, RUNTIME_LIBRARY_FORM, runtime_platform_key(), id, label,
                           members[0] == 0 ? "" : ", ", members);
    CHECK(written > 0 && (size_t)written < sizeof manifest);
    cJSON *item = catalog_item(base, id, "host", "native", version);
    cJSON_DeleteItemFromObjectCaseSensitive(item, "displayName");
    cJSON_AddStringToObject(item, "displayName", label);
    list_file(base, item, id, version, "host.json", manifest, 1);
    cJSON *listed = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(item, "versions"), version);
    cJSON_AddNumberToObject(listed, RUNTIME_LIBRARY_FORM_MEMBER, RUNTIME_LIBRARY_FORM);
}

/** A file reference to a copy of source, served as key of id's version. */
static inline cJSON *served_copy(const install_base *base, const char *id, const char *version, const char *key,
                                 const char *source) {
    char rest[512];
    size_t length = 0;
    uint64_t size = 0;
    char sha256[DOWNLOAD_SHA256_HEX_SIZE];
    char *url = NULL;
    uint8_t *bytes = spisor_read_file_reporting(source, &length, &(spisor_read_outcome){SPISOR_READ_FAILED});
    snprintf(rest, sizeof rest, "files/%s/%s/%s", id, version, key);
    write_in(base->catalog, rest, "");
    char *path = runtime_joined(base->catalog, rest);
    CHECK(bytes != NULL && spisor_replace_file(path, bytes, length) == SPISOR_OK);
    CHECK(runtime_sha256_file_sized(path, sha256, &size) == SPISOR_OK);
    runtime_catalog_file_url_of_path(RUNTIME_HOST_IS_WINDOWS, path, &url);
    cJSON *reference = cJSON_CreateObject();
    cJSON_AddStringToObject(reference, "url", url);
    cJSON_AddStringToObject(reference, "sha256", sha256);
    cJSON_AddNumberToObject(reference, "size", (double)size);
    spisor_memory_release(url);
    spisor_memory_release(path);
    spisor_memory_release(bytes);
    return reference;
}

/** list_native_manifest with a program for this platform, a copy of the file at source. */
static inline void list_native_program(install_base *base, const char *id, const char *version, const char *label,
                                       const char *source, const char *members) {
    char *key = runtime_executable_key(id, runtime_platform_key());
    list_native_manifest(base, id, version, label, members);
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(base->items, id), "versions");
    cJSON *platforms = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(versions, version),
                                                        "platforms");
    cJSON *files = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetObjectItemCaseSensitive(platforms, runtime_platform_key()), "files");
    cJSON_AddItemToObject(files, key, served_copy(base, id, version, key, source));
    spisor_memory_release(key);
}

/** A loader host for application, its host.json the loader standard asking for commands, background hosts and required plugins. */
static inline void list_loader_requiring(install_base *base, const char *loader_id, const char *version, cJSON *application,
                                         const char *commands_json, int minimum, const char *background_json,
                                         const char *plugins_json) {
    cJSON *standard = cJSON_CreateObject();
    cJSON_AddItemToObject(standard, "application", cJSON_Duplicate(application, 1));
    cJSON *path_commands = cJSON_AddObjectToObject(standard, "pathCommands");
    cJSON_AddItemToObject(path_commands, "requested", parsed(commands_json));
    cJSON_AddNumberToObject(path_commands, "minimum", minimum);
    cJSON_AddItemToObject(path_commands, "words", parsed("[\"loader\"]"));
    cJSON_AddItemToObject(standard, "background", parsed(background_json));
    cJSON_AddItemToObject(standard, "plugins", parsed(plugins_json));
    char *text = cJSON_PrintUnformatted(standard);
    cJSON_Delete(standard);
    cJSON *item = catalog_item(base, loader_id, "host", "native", version);
    if (cJSON_GetObjectItemCaseSensitive(item, "application") == NULL) {
        cJSON_AddItemToObject(item, "application", application);
    } else {
        cJSON_Delete(application);
    }
    list_file(base, item, loader_id, version, "host.json", text, 0);
    cJSON_free(text);
}

/** list_loader_requiring with no required plugins. */
static inline void list_loader(install_base *base, const char *loader_id, const char *version, cJSON *application,
                               const char *commands_json, int minimum, const char *background_json) {
    list_loader_requiring(base, loader_id, version, application, commands_json, minimum, background_json, "[]");
}

/**
 * spisor-host and the runtime, and what a plugin of the fixture language installs beside it: fixture-one-host, which
 * runs on native, and forebay-library.
 */
static inline void list_foundation(install_base *base) {
    list_host(base, "spisor-host", "1.0.0", "native", NULL);
    list_library(base, "runtime", "0.1.0");
    list_language_host(base, "fixture-one", "native", "1.0.0", "{\"entry\": \"program\", \"runtime\": \"native\"}");
    list_library(base, "forebay-library", "0.1.2");
}

static inline char *index_path_of(const install_base *base) {
    return runtime_joined(base->catalog, "catalog.json");
}

static inline void write_catalog_of(const install_base *base, const char *name) {
    cJSON *index = cJSON_CreateObject();
    cJSON_AddNumberToObject(index, "format", RUNTIME_CATALOG_FORMAT);
    cJSON_AddItemToObject(index, "items", cJSON_Duplicate(base->items, 1));
    char *text = cJSON_PrintUnformatted(index);
    cJSON_Delete(index);
    write_in(base->catalog, name, text);
    cJSON_free(text);
}

static inline void write_catalog(const install_base *base) {
    write_catalog_of(base, "catalog.json");
}

static inline cJSON *local_sources(const install_base *base) {
    cJSON *source = cJSON_CreateObject();
    cJSON_AddStringToObject(source, "kind", "local");
    char *path = index_path_of(base);
    cJSON_AddStringToObject(source, "path", path);
    spisor_memory_release(path);
    cJSON *sources = cJSON_CreateArray();
    cJSON_AddItemToArray(sources, source);
    return sources;
}

/** install's ecosystem over base's catalog with the members of extra_json added, environment taking PATH as given. */
static inline catalog_answer install_with(const install_base *base, const char *extra_json, cJSON *environment) {
    cJSON *argument = parsed(extra_json);
    if (!cJSON_HasObjectItem(argument, "sources")) {
        cJSON_AddItemToObject(argument, "sources", local_sources(base));
    }
    cJSON_AddItemToObject(argument, "places", places_of(base));
    cJSON_AddItemToObject(argument, "environment", environment == NULL ? environment_of(base) : environment);
    return install_call(INSTALL_ECOSYSTEM, argument);
}

static inline cJSON *expect_report(catalog_answer answer, const char *label) {
    if (answer.status != SPISOR_OK) {
        char *printed = answer.tree == NULL ? NULL : cJSON_PrintUnformatted(answer.tree);
        fprintf(stderr, "%s: install refused: %s\n", label, printed == NULL ? "(nothing)" : printed);
        cJSON_free(printed);
        check_failures++;
    }
    return answer.tree;
}

/** The ids of the report's installed rows, sorted, as one JSON array. */
static inline cJSON *installed_ids(const cJSON *report) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *installed = cJSON_GetObjectItemCaseSensitive(report, "installed");
    int count = cJSON_GetArraySize(installed);
    const char *names[64];
    for (int index = 0; index < count && index < 64; index++) {
        names[index] = text_at(cJSON_GetArrayItem(installed, index), "id");
    }
    for (int outer = 0; outer < count && outer < 64; outer++) {
        for (int inner = outer + 1; inner < count && inner < 64; inner++) {
            if (strcmp(names[inner], names[outer]) < 0) {
                const char *swap = names[outer];
                names[outer] = names[inner];
                names[inner] = swap;
            }
        }
    }
    for (int index = 0; index < count && index < 64; index++) {
        cJSON_AddItemToArray(ids, cJSON_CreateString(names[index]));
    }
    return ids;
}

static inline void expect_installed_ids(const cJSON *report, const char *expected_json, const char *label) {
    cJSON *ids = installed_ids(report);
    expect_json(ids, expected_json, label);
    cJSON_Delete(ids);
}

/** The merged ecosystem settings of spisor-host's home and the portable place. */
static inline cJSON *ecosystem_settings(const install_base *base, int application, int portable) {
    char *home = runtime_joined(base->state, "home/spisor-host");
    char *no_home = runtime_joined(base->root, "no-home");
    cJSON *argument = cJSON_CreateObject();
    cJSON_AddStringToObject(argument, "home", application ? home : no_home);
    if (portable) {
        cJSON_AddStringToObject(argument, "portable", base->portable);
    }
    cJSON *refusal = NULL;
    cJSON *values = runtime_ecosystem_settings_values(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(argument, "home")),
                                                      cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(argument, "portable")),
                                                      &refusal);
    CHECK(values != NULL && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(argument);
    spisor_memory_release(no_home);
    spisor_memory_release(home);
    return values;
}

static inline void set_portable(const install_base *base, const char *key, cJSON *value) {
    char *home = runtime_joined(base->state, "home/spisor-host");
    cJSON *refusal = NULL;
    CHECK(runtime_set_ecosystem_setting(home, base->portable, key, value, RUNTIME_SETTINGS_LAYER_PORTABLE, &refusal) == 1);
    cJSON_Delete(refusal);
    cJSON_Delete(value);
    spisor_memory_release(home);
}

#if defined(_WIN32)
#define ENVIRONMENT_KEY L"Environment"
#define READ_FLAGS (RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND)

typedef struct registry_text {
    wchar_t text[8192];
    DWORD type;
    int present;
} registry_text;

static inline void read_registry_value(const wchar_t *name, registry_text *value) {
    DWORD size = sizeof value->text;
    value->type = 0;
    value->text[0] = L'\0';
    value->present = RegGetValueW(HKEY_CURRENT_USER, ENVIRONMENT_KEY, name, READ_FLAGS, &value->type, value->text, &size) ==
                     ERROR_SUCCESS;
}
#endif

/** The real user Path as it was before the suite, which no test may touch. */
typedef struct user_path_guard {
#if defined(_WIN32)
    registry_text before;
#else
    int unused;
#endif
} user_path_guard;

static inline void guard_user_path(user_path_guard *guard) {
#if defined(_WIN32)
    read_registry_value(L"Path", &guard->before);
#else
    guard->unused = 0;
#endif
}

static inline void expect_user_path_unchanged(const user_path_guard *guard) {
#if defined(_WIN32)
    registry_text after;
    read_registry_value(L"Path", &after);
    CHECK(guard->before.present == after.present && guard->before.type == after.type &&
          wcscmp(guard->before.text, after.text) == 0);
#else
    (void)guard;
#endif
}

#endif
