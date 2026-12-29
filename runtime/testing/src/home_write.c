#include "home_write.h"

#include <stdio.h>
#include <string.h>

#include "active_set.h"
#include "boot_hint.h"
#include "cache_folders.h"
#include "cache_marker.h"
#include "cache_place.h"
#include "refusal_json.h"
#include "registered_host.h"
#include "registry.h"
#include "catalog.h"
#include "catalog_source.h"
#include "text_builder.h"
#include "config.h"
#include "definition_support.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "holders.h"
#include "hosts.h"
#include "hosts_layers.h"
#include "install_settings.h"
#include "paths.h"
#include "runtime/secrets.h"
#include "sha256_file.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "spisor/file.h"
#include "spisor/path.h"
#include "session_list.h"

#define REGISTERED_HOST_VERSION "1.0.0"
#define HINTED_HOST_VERSION "2.0.0"
#define PROVENANCE_METHOD "testing"
#define INSTALLED_AT_MILLISECONDS 1767225600000.0
#define ACCESS_SETTING_TARGET "setting:"
#define WRITE_FIX "check that the base is a folder this process can write"

static spisor_status refuse_write(spisor_refusal *refusal, const char *detail) {
    return spisor_refuse_as(refusal, SPISOR_REFUSED, detail, WRITE_FIX);
}

/** A write's answer as a status: OUT_OF_MEMORY passes, any other failure is refused naming `what`. */
static spisor_status written(spisor_status status, const char *what, spisor_refusal *refusal) {
    return status == SPISOR_OK || status == SPISOR_OUT_OF_MEMORY ? status : refuse_write(refusal, what);
}

/** A writer's problem text as a status: none is memory running out; it is freed. */
static spisor_status refuse_problem(char *problem, spisor_refusal *refusal) {
    spisor_status status = problem == NULL ? SPISOR_OUT_OF_MEMORY : refuse_write(refusal, problem);
    spisor_memory_release(problem);
    return status;
}

static spisor_status write_bytes(const char *path, const uint8_t *bytes, size_t length) {
    const char *const up[1] = {".."};
    char *parent = runtime_cache_resolve(path, up, 1);
    spisor_status status = parent == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(parent);
    spisor_memory_release(parent);
    return status == SPISOR_OK ? spisor_replace_file(path, bytes, length) : status;
}

static spisor_status write_json(const char *path, const cJSON *json) {
    char *text = cJSON_PrintUnformatted(json);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY : write_bytes(path, (const uint8_t *)text, strlen(text));
    cJSON_free(text);
    return status;
}

/** Lists id in items as an item of kind at version, with no files; NULL when memory runs out. */
static cJSON *listed_item(cJSON *items, const char *id, const char *kind, const char *version) {
    cJSON *item = cJSON_AddObjectToObject(items, id);
    cJSON *versions = item == NULL ? NULL : cJSON_AddObjectToObject(item, "versions");
    cJSON *listed = versions == NULL ? NULL : cJSON_AddObjectToObject(versions, version);
    int built = listed != NULL && cJSON_AddObjectToObject(listed, "files") != NULL &&
                cJSON_AddStringToObject(item, "kind", kind) != NULL &&
                cJSON_AddStringToObject(item, "latest", version) != NULL;
    return built ? item : NULL;
}

/** Lists each layer's language-host item and each install written in a language; 0 when memory runs out. */
static int list_items(const runtime_testing_prepared_home *home, cJSON *items) {
    int listed = 1;
    for (size_t index = 0; listed && index < home->layer_count; index++) {
        const runtime_testing_layer *layer = &home->layers[index];
        char *id = runtime_language_host_id(layer->language);
        cJSON *item = id == NULL ? NULL : listed_item(items, id, "language-host", HINTED_HOST_VERSION);
        listed = item != NULL && cJSON_AddStringToObject(item, "language", layer->language) != NULL &&
                 cJSON_AddStringToObject(item, "runtime", layer->runtime) != NULL;
        spisor_memory_release(id);
    }
    for (size_t index = 0; listed && index < home->install_count; index++) {
        const runtime_testing_prepared_install *install = &home->installs[index];
        const char *language = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(install->manifest, "language"));
        int skipped = language == NULL || cJSON_HasObjectItem(items, install->id);
        cJSON *item = skipped ? NULL : listed_item(items, install->id, "plugin", install->version);
        listed = skipped || (item != NULL && cJSON_AddStringToObject(item, "language", language) != NULL);
    }
    for (size_t index = 0; listed && index < home->item_count; index++) {
        const runtime_testing_prepared_item *staged = &home->items[index];
        cJSON *item = listed_item(items, staged->id, staged->kind, staged->version);
        listed = item != NULL && cJSON_AddStringToObject(item, "runtime", staged->runtime) != NULL &&
                 (staged->language == NULL || cJSON_AddStringToObject(item, "language", staged->language) != NULL);
    }
    return listed;
}

static spisor_status write_catalog(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    cJSON *catalog = cJSON_CreateObject();
    cJSON *items = catalog == NULL || cJSON_AddNumberToObject(catalog, "format", RUNTIME_CATALOG_FORMAT) == NULL
                       ? NULL
                       : cJSON_AddObjectToObject(catalog, "items");
    spisor_status status = items != NULL && list_items(home, items) ? write_json(home->layout.catalog, catalog)
                                                                     : SPISOR_OUT_OF_MEMORY;
    cJSON_Delete(catalog);
    return written(status, "the catalog index cannot be written", refusal);
}

static const runtime_testing_prepared_item *staged_host(const runtime_testing_prepared_home *home) {
    for (size_t index = 0; index < home->item_count; index++) {
        if (strcmp(home->items[index].kind, "host") == 0) {
            return &home->items[index];
        }
    }
    return NULL;
}

/** The version the host is registered at: its staged host item's, else REGISTERED_HOST_VERSION. */
static const char *registered_version(const runtime_testing_prepared_home *home) {
    const runtime_testing_prepared_item *host = staged_host(home);
    return host == NULL ? REGISTERED_HOST_VERSION : host->version;
}

/** Adds to identity what the staged host's own host.json says for its layers to read; 0 when memory runs out. */
static int add_staged_facts(cJSON *identity, const runtime_testing_prepared_item *host) {
    if (host == NULL) {
        return 1;
    }
    return cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(host->manifest, "plugins"))
               ? runtime_add_standard_facts(identity, host->manifest)
               : runtime_registry_copy_host_facts(identity, host->manifest);
}

/** What the host's start would tell hosts' register: who it is, at the home it runs in, with no command. */
static cJSON *identity_of(const runtime_testing_prepared_home *home) {
    cJSON *identity = cJSON_CreateObject();
    if (identity == NULL || cJSON_AddStringToObject(identity, "id", home->host_id) == NULL ||
        cJSON_AddStringToObject(identity, "version", registered_version(home)) == NULL ||
        cJSON_AddStringToObject(identity, "home", home->layout.application) == NULL ||
        cJSON_AddFalseToObject(identity, "requiresCommand") == NULL ||
        cJSON_AddArrayToObject(identity, "commands") == NULL || !add_staged_facts(identity, staged_host(home))) {
        cJSON_Delete(identity);
        return NULL;
    }
    return identity;
}

/** The provenance hosts' provenance answers for a host installed by this library at a fixed time. */
static cJSON *provenance_of(const runtime_testing_prepared_home *home, const cJSON *environment, cJSON **refusal) {
    cJSON *origin = cJSON_CreateObject();
    cJSON *provenance = NULL;
    runtime_hosts_provenance_request request = {origin, home->host_id, home->layout.application, environment, 1,
                                                INSTALLED_AT_MILLISECONDS};
    *refusal = NULL;
    if (origin != NULL && cJSON_AddStringToObject(origin, "method", PROVENANCE_METHOD) != NULL &&
        cJSON_AddStringToObject(origin, "version", registered_version(home)) != NULL) {
        provenance = runtime_hosts_provenance(&request, refusal);
    }
    cJSON_Delete(origin);
    return provenance;
}

/** Registers the host through hosts' register, as its first start does. */
static spisor_status register_host(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    cJSON *environment = runtime_testing_layout_environment(&home->layout);
    cJSON *identity = identity_of(home);
    cJSON *operation_refusal = NULL;
    cJSON *provenance = environment == NULL ? NULL : provenance_of(home, environment, &operation_refusal);
    runtime_hosts_registration_request request = {.state = home->layout.state,
                                                  .identity = identity,
                                                  .provenance = provenance,
                                                  .environment = environment};
    cJSON *registered = identity == NULL || provenance == NULL ? NULL : runtime_hosts_register(&request,
                                                                                               &operation_refusal);
    spisor_status status = registered != NULL ? SPISOR_OK : runtime_refuse_json(refusal, operation_refusal);
    cJSON_Delete(registered);
    cJSON_Delete(provenance);
    cJSON_Delete(identity);
    cJSON_Delete(environment);
    return status;
}

static spisor_status hold_host(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    char *problem = NULL;
    char *path;
    runtime_holders_record record = runtime_no_holders();
    spisor_status status;
    if (home->holder == 0) {
        return SPISOR_OK;
    }
    path = runtime_holders_path(home->layout.state, home->host_id, RUNTIME_JSON_EXTENSION, &problem);
    if (path == NULL) {
        return refuse_problem(problem, refusal);
    }
    status = runtime_add_holder(&record, (double)home->holder) ? runtime_write_holders(path, &record)
                                                                : SPISOR_OUT_OF_MEMORY;
    runtime_free_holders(&record);
    spisor_memory_release(path);
    return written(status, "the host's processes record cannot be written", refusal);
}

/** Hints the libraries for each layer's language-host item, at the version the catalog lists it. */
static spisor_status hint_libraries(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    for (size_t index = 0; index < home->layer_count; index++) {
        char *problem = NULL;
        char *id = runtime_language_host_id(home->layers[index].language);
        int hinted = id != NULL &&
                     runtime_write_boot_hint(home->layout.cache, id, home->libraries, HINTED_HOST_VERSION, &problem);
        spisor_memory_release(id);
        if (!hinted) {
            return refuse_problem(problem, refusal);
        }
    }
    for (size_t index = 0; index < home->item_count; index++) {
        char *problem = NULL;
        const runtime_testing_prepared_item *item = &home->items[index];
        if (!runtime_write_boot_hint(home->layout.cache, item->id, home->libraries, item->version, &problem)) {
            return refuse_problem(problem, refusal);
        }
    }
    return SPISOR_OK;
}

static spisor_status copy_file(const char *from, const char *to) {
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    size_t length = 0;
    uint8_t *bytes = spisor_read_file_reporting(from, &length, &outcome);
    spisor_status status = bytes != NULL                           ? write_bytes(to, bytes, length)
                           : outcome == SPISOR_READ_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                                   : SPISOR_REFUSED;
    spisor_memory_release(bytes);
    return status;
}

/** Records the file at path under key in hashes and sizes, as an install records what it stored. */
static spisor_status record_file(const char *path, const char *key, cJSON *hashes, cJSON *sizes) {
    char hex[DOWNLOAD_SHA256_HEX_SIZE];
    uint64_t size = 0;
    spisor_status status = runtime_sha256_file_sized(path, hex, &size);
    if (status != SPISOR_OK) {
        return status;
    }
    return cJSON_AddStringToObject(hashes, key, hex) != NULL && cJSON_AddNumberToObject(sizes, key, (double)size) != NULL
               ? SPISOR_OK
               : SPISOR_OUT_OF_MEMORY;
}

/** The key of name below prefix, with / separators as a marker records it; NULL when memory runs out. */
static char *key_below(const char *prefix, const char *name) {
    const char *parts[3] = {prefix, "/", name};
    return prefix == NULL ? spisor_copy_text(name) : spisor_joined_text(parts, 3);
}

/** Copies the folder from into to, recording each file under its key below prefix, NULL for the folder itself. */
static spisor_status copy_tree(const char *from, const char *to, const char *prefix, cJSON *hashes, cJSON *sizes) {
    spisor_directory_listing listing = {NULL, 0};
    spisor_status status = spisor_list_directory(from, &listing);
    for (size_t index = 0; status == SPISOR_OK && index < listing.count; index++) {
        const spisor_directory_entry *entry = &listing.entries[index];
        const char *source_segments[2] = {from, entry->name};
        const char *target_segments[2] = {to, entry->name};
        char *source = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, source_segments, 2);
        char *target = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, target_segments, 2);
        char *key = key_below(prefix, entry->name);
        if (source == NULL || target == NULL || key == NULL) {
            status = SPISOR_OUT_OF_MEMORY;
        } else if (entry->is_directory) {
            status = copy_tree(source, target, key, hashes, sizes);
        } else if (!entry->is_file) {
            status = SPISOR_REFUSED;
        } else {
            status = copy_file(source, target);
            status = status == SPISOR_OK ? record_file(target, key, hashes, sizes) : status;
        }
        spisor_memory_release(key);
        spisor_memory_release(target);
        spisor_memory_release(source);
    }
    spisor_free_directory_listing(&listing);
    return status;
}

/** Has the home's active set, made when there is none, hold what is installed as id at version, as an install does. */
static spisor_status hold_in_set(const char *cache, const char *id, const char *version) {
    int out_of_memory = 0;
    char *problem = NULL;
    cJSON *read = runtime_read_active_set(cache, &out_of_memory);
    cJSON *set = read != NULL || out_of_memory ? read : cJSON_CreateObject();
    int held = set != NULL && runtime_put_active_bundle(set, cache, id, version, &out_of_memory) &&
               runtime_replace_active_set(cache, set, &problem);
    spisor_status status = held ? SPISOR_OK : problem == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    spisor_memory_release(problem);
    cJSON_Delete(set);
    return status;
}

/** Installs the staged item's folder as its version in the cache, marked with every file it holds. */
static spisor_status place_item(const char *cache, const runtime_testing_prepared_item *item, spisor_refusal *refusal) {
    cJSON *hashes = cJSON_CreateObject();
    cJSON *sizes = cJSON_CreateObject();
    spisor_status status = SPISOR_OUT_OF_MEMORY;
    if (hashes != NULL && sizes != NULL) {
        status = copy_tree(item->directory, item->bundle, NULL, hashes, sizes);
    }
    if (status == SPISOR_OK) {
        status = runtime_cache_write_marker(item->bundle, hashes, sizes);
    }
    if (status == SPISOR_OK) {
        status = hold_in_set(cache, item->id, item->version);
    }
    cJSON_Delete(sizes);
    cJSON_Delete(hashes);
    return written(status, "a staged item cannot be copied into the cache", refusal);
}

static spisor_status mark_installed(const runtime_testing_prepared_install *install, const char *manifest_path) {
    const char *entry = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(install->manifest, "entry"));
    cJSON *hashes = cJSON_CreateObject();
    cJSON *sizes = cJSON_CreateObject();
    spisor_status status = hashes == NULL || sizes == NULL ? SPISOR_OUT_OF_MEMORY
                                                           : record_file(manifest_path, RUNTIME_PLUGIN_MANIFEST, hashes,
                                                                         sizes);
    if (status == SPISOR_OK && install->entry != NULL) {
        status = record_file(install->entry, entry, hashes, sizes);
    }
    if (status == SPISOR_OK) {
        status = runtime_cache_write_marker(install->bundle, hashes, sizes);
    }
    cJSON_Delete(sizes);
    cJSON_Delete(hashes);
    return status;
}

static spisor_status place_bundle(const runtime_testing_prepared_install *install) {
    const char *segments[2] = {install->bundle, RUNTIME_PLUGIN_MANIFEST};
    char *manifest_path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    spisor_status status = manifest_path == NULL ? SPISOR_OUT_OF_MEMORY : write_json(manifest_path, install->manifest);
    if (status == SPISOR_OK && install->entry != NULL) {
        status = copy_file(install->entry_source, install->entry);
    }
    if (status == SPISOR_OK) {
        status = mark_installed(install, manifest_path);
    }
    spisor_memory_release(manifest_path);
    return status;
}

/** Whether an access setting the manifest declares lies inside the record at `key`. */
static int holds_access_setting(const cJSON *access, const char *key) {
    const cJSON *entry;
    size_t length = strlen(key);
    cJSON_ArrayForEach(entry, access) {
        const char *target = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "target"));
        if (target != NULL && strncmp(target, ACCESS_SETTING_TARGET, strlen(ACCESS_SETTING_TARGET)) == 0 &&
            strncmp(target + strlen(ACCESS_SETTING_TARGET), key, length) == 0 &&
            target[strlen(ACCESS_SETTING_TARGET) + length] == '.') {
            return 1;
        }
    }
    return 0;
}

static char *inner_key(const char *key, const char *member) {
    size_t size = strlen(key) + 1 + strlen(member) + 1;
    char *inner = spisor_memory_allocate(size);
    if (inner != NULL) {
        snprintf(inner, size, "%s.%s", key, member);
    }
    return inner;
}

/**
 * Sets `value` at `key` as the user's set through the host would, so an access setting lands in the access store. A
 * record holding one inside it is set member by member, since a set of the whole record reaches no store.
 */
static spisor_status set_setting(const runtime_config_request *install, const char *key, const cJSON *value,
                                 spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    if (cJSON_IsObject(value) && holds_access_setting(install->access, key)) {
        for (const cJSON *member = value->child; status == SPISOR_OK && member != NULL; member = member->next) {
            char *inner = inner_key(key, member->string);
            status = inner == NULL ? SPISOR_OUT_OF_MEMORY : set_setting(install, inner, member, refusal);
            spisor_memory_release(inner);
        }
        return status;
    }
    runtime_config_request request = *install;
    cJSON *previous = NULL;
    int secret = 0;
    request.key = key;
    request.value = value;
    status = runtime_config_set_value(&request, &previous, &secret, refusal);
    cJSON_Delete(previous);
    return status;
}

static spisor_status set_settings(const runtime_testing_layout *layout, const runtime_testing_prepared_install *install,
                                  spisor_refusal *refusal) {
    runtime_secret_places places = {sizeof(runtime_secret_places), layout->secrets_file,
                                    (uint32_t)layout->force_file_store};
    runtime_config_request request = runtime_config_request_of(layout->application, layout->portable);
    spisor_status status = SPISOR_OK;
    request.plugin = install->id;
    request.config = cJSON_GetObjectItemCaseSensitive(install->manifest, "config");
    request.settings = cJSON_GetObjectItemCaseSensitive(install->manifest, "settings");
    request.access = cJSON_GetObjectItemCaseSensitive(install->manifest, "access");
    request.places = &places;
    for (const cJSON *setting = install->settings == NULL ? NULL : install->settings->child;
         status == SPISOR_OK && setting != NULL; setting = setting->next) {
        status = set_setting(&request, setting->string, setting, refusal);
    }
    return status;
}

spisor_status runtime_testing_place_install(const runtime_testing_layout *layout,
                                            const runtime_testing_prepared_install *install, spisor_refusal *refusal) {
    spisor_status placed = place_bundle(install);
    if (placed == SPISOR_OK) {
        placed = hold_in_set(layout->cache, install->id, install->version);
    }
    spisor_status status = written(placed, "a plugin's bundle cannot be written", refusal);
    return status == SPISOR_OK ? set_settings(layout, install, refusal) : status;
}

static runtime_install_settings settings_of(const runtime_testing_layout *layout) {
    runtime_install_settings settings;
    settings.home = layout->application;
    settings.portable = layout->portable;
    settings.state = layout->state;
    return settings;
}

static cJSON *installed_ids(const runtime_testing_prepared_home *home) {
    cJSON *ids = cJSON_CreateArray();
    for (size_t index = 0; ids != NULL && index < home->install_count; index++) {
        if (!cJSON_AddItemToArray(ids, cJSON_CreateString(home->installs[index].id))) {
            cJSON_Delete(ids);
            ids = NULL;
        }
    }
    return ids;
}

static spisor_status enable_installs(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    runtime_install_settings settings = settings_of(&home->layout);
    cJSON *operation_refusal = NULL;
    cJSON *ids;
    int enabled;
    if (home->install_count == 0) {
        return SPISOR_OK;
    }
    ids = installed_ids(home);
    if (ids == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    enabled = runtime_install_enable_plugins(&settings, ids, "portable", &operation_refusal);
    cJSON_Delete(ids);
    return enabled ? SPISOR_OK : runtime_refuse_json(refusal, operation_refusal);
}

static spisor_status record_catalog_source(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    runtime_install_settings settings = settings_of(&home->layout);
    runtime_catalog_location location = {1, home->layout.catalog};
    cJSON *operation_refusal = NULL;
    cJSON *sources = cJSON_CreateArray();
    cJSON *source = runtime_catalog_source_json(&location);
    int recorded;
    if (sources == NULL || source == NULL || !cJSON_AddItemToArray(sources, source)) {
        cJSON_Delete(source);
        cJSON_Delete(sources);
        return SPISOR_OUT_OF_MEMORY;
    }
    recorded = runtime_install_record_sources(&settings, sources, &operation_refusal);
    cJSON_Delete(sources);
    return recorded ? SPISOR_OK : runtime_refuse_json(refusal, operation_refusal);
}

/** The folder standing in for the user's PATH, which a command a host requests must find standing. */
static spisor_status make_path_entries(const runtime_testing_layout *layout, spisor_refusal *refusal) {
    return written(spisor_make_directories(layout->path_entries), "the path entries folder", refusal);
}

/** The list of what the held host's session runs, as the launch that began it writes it; nothing for one nobody holds. */
static spisor_status begin_session_list(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    if (home->holder == 0) {
        return SPISOR_OK;
    }
    cJSON *places = cJSON_CreateObject();
    cJSON *operation_refusal = NULL;
    int is_other = 0;
    int begun = cJSON_AddStringToObject(places, "state", home->layout.state) != NULL &&
                cJSON_AddStringToObject(places, "cache", home->layout.cache) != NULL &&
                cJSON_AddStringToObject(places, "portable", home->layout.portable) != NULL &&
                runtime_begin_session_list(places, home->host_id, &is_other, &operation_refusal);
    cJSON_Delete(places);
    return begun ? SPISOR_OK : runtime_refuse_json(refusal, operation_refusal);
}

spisor_status runtime_testing_write_home(const runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    spisor_status status = make_path_entries(&home->layout, refusal);
    if (status == SPISOR_OK) {
        status = write_catalog(home, refusal);
    }
    if (status == SPISOR_OK) {
        status = register_host(home, refusal);
    }
    if (status == SPISOR_OK) {
        status = hold_host(home, refusal);
    }
    if (status == SPISOR_OK) {
        status = hint_libraries(home, refusal);
    }
    for (size_t index = 0; status == SPISOR_OK && index < home->item_count; index++) {
        status = place_item(home->layout.cache, &home->items[index], refusal);
    }
    for (size_t index = 0; status == SPISOR_OK && index < home->install_count; index++) {
        status = runtime_testing_place_install(&home->layout, &home->installs[index], refusal);
    }
    if (status == SPISOR_OK) {
        status = enable_installs(home, refusal);
    }
    if (status == SPISOR_OK) {
        status = record_catalog_source(home, refusal);
    }
    return status == SPISOR_OK ? begin_session_list(home, refusal) : status;
}

spisor_status runtime_testing_empty_base(const char *base) {
    spisor_directory_listing listing = {NULL, 0};
    spisor_status status = spisor_list_directory(base, &listing);
    for (size_t index = 0; status == SPISOR_OK && index < listing.count; index++) {
        const char *segments[2] = {base, listing.entries[index].name};
        char *path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
        status = path == NULL ? SPISOR_OUT_OF_MEMORY : runtime_remove_tree(path);
        spisor_memory_release(path);
    }
    spisor_free_directory_listing(&listing);
    return status;
}
