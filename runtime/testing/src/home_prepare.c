#include "home_prepare.h"

#include <string.h>

#include "boot_hint.h"
#include "cache_place.h"
#include "cache_marker.h"
#include "catalog_patterns.h"
#include "config.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "hosts_layers.h"
#include "node_json_file.h"
#include "paths.h"
#include "registry.h"
#include "spisor/allocation.h"
#include "spisor/definition.h"
#include "spisor/file.h"
#include "naula/json.h"
#include "spisor/json_value.h"
#include "spisor/path.h"
#include "environment_names.h"

#define BASE_FIX "pass the absolute path of an empty folder that exists"
#define INSTALL_FIX                                                                                                   \
    "give each install a plugin.json record with an id, a version and an entry below its bundle, an absolute entry " \
    "source that exists, and settings that are a record or NULL"
#define LAYER_FIX "give each layer a language name and the runtime javascript, jvm or native, each language once"
#define ITEM_FIX                                                                                                      \
    "pass the absolute folder stage-bundle staged each language-host, interface or host item into, each item and "    \
    "each language once, and a host item only for the registered host"
#define LIBRARY_FIX "give each library an id, an absolute directory, and a version or a library.json declaring one"

static spisor_status refuse(spisor_refusal *refusal, const char *detail, const char *fix) {
    return spisor_refuse_as(refusal, SPISOR_MALFORMED, detail, fix);
}

static spisor_status check_base(const char *base, spisor_refusal *refusal) {
    spisor_directory_listing listing = {NULL, 0};
    runtime_entry_kind kind;
    spisor_status listed;
    if (base == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, base)) {
        return refuse(refusal, "the base is absent or not an absolute path", BASE_FIX);
    }
    kind = runtime_probe_entry(base);
    if (kind == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (kind != RUNTIME_ENTRY_DIRECTORY) {
        return refuse(refusal, "the base is no folder that exists", BASE_FIX);
    }
    listed = spisor_list_directory(base, &listing);
    if (listed == SPISOR_OK && listing.count > 0) {
        listed = refuse(refusal, "the base is not empty", BASE_FIX);
    } else if (listed == SPISOR_REFUSED) {
        listed = refuse(refusal, "the base cannot be listed", BASE_FIX);
    }
    spisor_free_directory_listing(&listing);
    return listed;
}

static const char *text_member(const cJSON *object, const char *name) {
    const char *text = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(object, name));
    return text == NULL || text[0] == '\0' ? NULL : text;
}

/** A RECORD as JSON into *json; MALFORMED for anything else, NULL included unless `optional`. */
static spisor_status record_json(const spisor_value *value, int optional, cJSON **json) {
    *json = NULL;
    if (value == NULL) {
        return optional ? SPISOR_OK : SPISOR_MALFORMED;
    }
    if (value->kind != SPISOR_VALUE_RECORD) {
        return SPISOR_MALFORMED;
    }
    return spisor_json_of_value(value, json);
}

/** OK for an absolute file that is there; MALFORMED for anything else; OUT_OF_MEMORY when the probe runs out. */
static spisor_status check_entry_source(const char *path) {
    spisor_file_presence presence;
    if (path == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, path)) {
        return SPISOR_MALFORMED;
    }
    presence = spisor_probe_file(path);
    return presence == SPISOR_FILE_PRESENT         ? SPISOR_OK
           : presence == SPISOR_FILE_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                   : SPISOR_MALFORMED;
}

static int is_same_path(const char *left, const char *right) {
    return RUNTIME_HOST_IS_WINDOWS ? spisor_equal_ignoring_ascii_case(left, right) : strcmp(left, right) == 0;
}

/** Whether entry, resolved inside bundle, is a file the bundle keeps for itself: its manifest or its marker. */
static int is_bundle_file(const char *bundle, const char *entry, int *out_of_memory) {
    const char *const names[2] = {RUNTIME_PLUGIN_MANIFEST, RUNTIME_INSTALL_MARKER};
    int found = 0;
    for (size_t index = 0; !found && !*out_of_memory && index < 2; index++) {
        char *path = runtime_cache_resolve(bundle, &names[index], 1);
        *out_of_memory = path == NULL;
        found = path != NULL && is_same_path(path, entry);
        spisor_memory_release(path);
    }
    return found;
}

/** The entry's path inside the bundle into prepared->entry; MALFORMED when it climbs out or names a bundle file. */
static spisor_status place_entry(runtime_testing_prepared_install *prepared, const char *entry) {
    char *bundle = runtime_cache_resolve(prepared->bundle, NULL, 0);
    int out_of_memory = 0;
    int inside;
    prepared->entry = bundle == NULL ? NULL : runtime_cache_resolve(bundle, &entry, 1);
    inside = prepared->entry != NULL && runtime_cache_is_strictly_inside(bundle, prepared->entry) &&
             !is_bundle_file(bundle, prepared->entry, &out_of_memory);
    spisor_memory_release(bundle);
    return prepared->entry == NULL || out_of_memory ? SPISOR_OUT_OF_MEMORY : inside ? SPISOR_OK : SPISOR_MALFORMED;
}

static spisor_status place_bundle(runtime_testing_prepared_install *prepared, const char *cache, const char *entry) {
    int out_of_memory = 0;
    prepared->bundle = runtime_cache_bundle_directory(cache, prepared->id, prepared->version, &out_of_memory);
    if (prepared->bundle == NULL) {
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_MALFORMED;
    }
    return entry == NULL ? SPISOR_OK : place_entry(prepared, entry);
}

static spisor_status place_settings_file(runtime_testing_prepared_install *prepared,
                                         const runtime_testing_layout *layout, spisor_refusal *refusal) {
    runtime_config_request request = runtime_config_request_of(layout->application, layout->portable);
    request.plugin = prepared->id;
    request.config = cJSON_GetObjectItemCaseSensitive(prepared->manifest, "config");
    request.settings = cJSON_GetObjectItemCaseSensitive(prepared->manifest, "settings");
    return runtime_config_settings_file(&request, &prepared->settings_file, refusal);
}

/** OK when the install carries its entry as `requires_entry` asks, else as check_entry_source answers. */
static spisor_status check_entry(const runtime_testing_install *install, const cJSON *manifest, int requires_entry) {
    if (!requires_entry && install->entry_source == NULL && text_member(manifest, "entry") == NULL) {
        return SPISOR_OK;
    }
    return text_member(manifest, "entry") == NULL ? SPISOR_MALFORMED : check_entry_source(install->entry_source);
}

static spisor_status read_install(const runtime_testing_install *install, int requires_entry,
                                  runtime_testing_prepared_install *prepared) {
    spisor_status status = record_json(install->manifest, 0, &prepared->manifest);
    if (status == SPISOR_OK) {
        status = record_json(install->settings, 1, &prepared->settings);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    prepared->id = text_member(prepared->manifest, "id");
    prepared->version = text_member(prepared->manifest, "version");
    prepared->entry_source = install->entry_source;
    if (prepared->id == NULL || prepared->version == NULL) {
        return SPISOR_MALFORMED;
    }
    return check_entry(install, prepared->manifest, requires_entry);
}

spisor_status runtime_testing_prepare_install(const runtime_testing_install *install,
                                              const runtime_testing_layout *layout, int requires_entry,
                                              runtime_testing_prepared_install *prepared, spisor_refusal *refusal) {
    spisor_status status;
    memset(prepared, 0, sizeof *prepared);
    status = read_install(install, requires_entry, prepared);
    if (status == SPISOR_OK) {
        status = place_bundle(prepared, layout->cache, text_member(prepared->manifest, "entry"));
    }
    if (status == SPISOR_MALFORMED) {
        return refuse(refusal, "an install is malformed, its bundle or entry climbs out of its folder, or its entry is a bundle file", INSTALL_FIX);
    }
    return status == SPISOR_OK ? place_settings_file(prepared, layout, refusal) : status;
}

static spisor_status prepare_installs(const runtime_testing_home_argument *argument,
                                      runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    if (argument->install_count == 0) {
        return SPISOR_OK;
    }
    if (argument->installs == NULL) {
        return refuse(refusal, "the installs are absent beside a count", INSTALL_FIX);
    }
    home->installs = spisor_memory_allocate(argument->install_count * sizeof *home->installs);
    if (home->installs == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    memset(home->installs, 0, argument->install_count * sizeof *home->installs);
    home->install_count = argument->install_count;
    for (size_t index = 0; status == SPISOR_OK && index < argument->install_count; index++) {
        status = runtime_testing_prepare_install(&argument->installs[index], &home->layout, 1, &home->installs[index],
                                                 refusal);
    }
    return status;
}

/** The version the library.json in directory declares, freed with cJSON_Delete through *declaration. */
static const char *declared_version(const char *directory, cJSON **declaration, int *out_of_memory) {
    const char *segments[2] = {directory, RUNTIME_LIBRARY_DECLARATION};
    char *path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    size_t length = 0;
    uint8_t *bytes = path == NULL ? NULL : spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = path == NULL || outcome == SPISOR_READ_OUT_OF_MEMORY;
    *declaration = NULL;
    if (bytes != NULL) {
        *out_of_memory = naula_json_parse_keeping_last_value(bytes, length, &*declaration, &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
    }
    spisor_memory_release(bytes);
    spisor_memory_release(path);
    return text_member(*declaration, "version");
}

static spisor_status add_library(cJSON *libraries, const char *id, const char *version, const char *directory,
                                 const char *binary) {
    cJSON *entry = cJSON_AddObjectToObject(libraries, id);
    int added = entry != NULL && cJSON_AddStringToObject(entry, "version", version) != NULL &&
                cJSON_AddStringToObject(entry, "directory", directory) != NULL &&
                (binary == NULL || cJSON_AddStringToObject(entry, "binary", binary) != NULL);
    return added ? SPISOR_OK : SPISOR_OUT_OF_MEMORY;
}

static spisor_status prepare_library(const runtime_boot_library *library, cJSON *libraries) {
    cJSON *declaration = NULL;
    int out_of_memory = 0;
    const char *version = library->version;
    spisor_status status;
    if (library->id == NULL || library->id[0] == '\0' || library->directory == NULL ||
        !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, library->directory) ||
        cJSON_GetObjectItemCaseSensitive(libraries, library->id) != NULL) {
        return SPISOR_MALFORMED;
    }
    if (version == NULL) {
        version = declared_version(library->directory, &declaration, &out_of_memory);
    }
    status = out_of_memory  ? SPISOR_OUT_OF_MEMORY
             : version == NULL ? SPISOR_MALFORMED
                               : add_library(libraries, library->id, version, library->directory, library->binary);
    cJSON_Delete(declaration);
    return status;
}

static spisor_status prepare_libraries(const runtime_testing_home_argument *argument,
                                       runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    if (argument->library_count > 0 && argument->libraries == NULL) {
        return refuse(refusal, "the libraries are absent beside a count", LIBRARY_FIX);
    }
    home->libraries = cJSON_CreateObject();
    if (home->libraries == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    for (size_t index = 0; status == SPISOR_OK && index < argument->library_count; index++) {
        status = prepare_library(&argument->libraries[index], home->libraries);
    }
    if (status == SPISOR_MALFORMED) {
        return refuse(refusal, "a library has no id or no absolute directory, is named twice, or has no version",
                      LIBRARY_FIX);
    }
    return status;
}

static int is_layer_runtime(const char *runtime) {
    return runtime != NULL && (strcmp(runtime, "javascript") == 0 || strcmp(runtime, "jvm") == 0 ||
                               strcmp(runtime, "native") == 0);
}

/** Takes the argument's layers into home when its size reaches them, each checked as lay_out_home documents. */
static spisor_status prepare_layers(const runtime_testing_home_argument *argument,
                                    runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    int given = spisor_has_shape(argument->size, SPISOR_SHAPE_THROUGH(runtime_testing_home_argument, layer_count));
    home->layers = given ? argument->layers : NULL;
    home->layer_count = given ? argument->layer_count : 0;
    if (home->layer_count > 0 && home->layers == NULL) {
        return refuse(refusal, "the layers are absent beside a count", LAYER_FIX);
    }
    for (size_t index = 0; index < home->layer_count; index++) {
        const runtime_testing_layer *layer = &home->layers[index];
        int repeated = 0;
        for (size_t earlier = 0; runtime_catalog_is_language(layer->language) && earlier < index; earlier++) {
            repeated = repeated || strcmp(home->layers[earlier].language, layer->language) == 0;
        }
        if (!runtime_catalog_is_language(layer->language) || repeated || !is_layer_runtime(layer->runtime)) {
            return refuse(refusal, "a layer names no language, names one twice, or names no runtime of the three",
                          LAYER_FIX);
        }
    }
    return SPISOR_OK;
}

static int is_staged_kind(const char *kind) {
    return kind != NULL &&
           (strcmp(kind, "language-host") == 0 || strcmp(kind, "interface") == 0 || strcmp(kind, "host") == 0);
}

/** Whether language is named by one of the home's layers or by one of its first count items. */
static int is_language_taken(const runtime_testing_prepared_home *home, const char *language, size_t count) {
    for (size_t index = 0; index < home->layer_count; index++) {
        if (strcmp(home->layers[index].language, language) == 0) {
            return 1;
        }
    }
    for (size_t index = 0; index < count; index++) {
        if (home->items[index].language != NULL && strcmp(home->items[index].language, language) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether id is the id of one of the home's first count items. */
static int is_id_taken(const runtime_testing_prepared_home *home, const char *id, size_t count) {
    for (size_t index = 0; index < count; index++) {
        if (strcmp(home->items[index].id, id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether a language host's id is `<language>-host`; *out_of_memory set when memory runs out asking. */
static int is_named_for_language(const char *id, const char *language, int *out_of_memory) {
    char *expected = runtime_language_host_id(language);
    int named = expected != NULL && strcmp(expected, id) == 0;
    *out_of_memory = expected == NULL;
    spisor_memory_release(expected);
    return named;
}

/** Whether id is the `<language>-host` of one of the home's layers; *out_of_memory set when memory runs out asking. */
static int is_layer_host_id(const runtime_testing_prepared_home *home, const char *id, int *out_of_memory) {
    int taken = 0;
    for (size_t index = 0; !taken && !*out_of_memory && index < home->layer_count; index++) {
        char *layer_id = runtime_language_host_id(home->layers[index].language);
        *out_of_memory = layer_id == NULL;
        taken = layer_id != NULL && strcmp(layer_id, id) == 0;
        spisor_memory_release(layer_id);
    }
    return taken;
}

/** Whether an interface item names no language, starts natively and takes no layer's host id. */
static int is_interface_shaped(const runtime_testing_prepared_home *home, const runtime_testing_prepared_item *item,
                               int *out_of_memory) {
    return item->language == NULL && strcmp(item->runtime, "native") == 0 &&
           !is_layer_host_id(home, item->id, out_of_memory);
}

/** Whether a host item is the home's registered host, names no language and starts natively. */
static int is_host_shaped(const runtime_testing_prepared_home *home, const runtime_testing_prepared_item *item) {
    return strcmp(item->id, home->host_id) == 0 && item->language == NULL && strcmp(item->runtime, "native") == 0;
}

/** Whether the item's members fit its kind, its id and language not taken by the home's earlier layers and items. */
static int is_item_shaped(const runtime_testing_prepared_home *home, size_t index, int *out_of_memory) {
    const runtime_testing_prepared_item *item = &home->items[index];
    int language_host = item->kind != NULL && strcmp(item->kind, "language-host") == 0;
    int shaped = is_staged_kind(item->kind) && item->id != NULL && runtime_catalog_is_item_id(item->id) &&
                 item->version != NULL && runtime_catalog_is_version(item->version) &&
                 is_layer_runtime(item->runtime) && !is_id_taken(home, item->id, index);
    if (shaped && strcmp(item->kind, "host") == 0) {
        return is_host_shaped(home, item);
    }
    if (!shaped || !language_host) {
        return shaped && is_interface_shaped(home, item, out_of_memory);
    }
    return runtime_catalog_is_language(item->language) && !is_language_taken(home, item->language, index) &&
           is_named_for_language(item->id, item->language, out_of_memory);
}

/** OK when everything below directory is a real file or folder, MALFORMED at a link, as the copy never follows one. */
static spisor_status holds_no_link(const char *directory) {
    spisor_directory_listing listing = {NULL, 0};
    spisor_status status = spisor_list_directory(directory, &listing);
    status = status == SPISOR_REFUSED ? SPISOR_MALFORMED : status;
    for (size_t index = 0; status == SPISOR_OK && index < listing.count; index++) {
        const spisor_directory_entry *entry = &listing.entries[index];
        const char *segments[2] = {directory, entry->name};
        char *path = entry->is_directory ? spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2) : NULL;
        if (!entry->is_directory && !entry->is_file) {
            status = SPISOR_MALFORMED;
        } else if (entry->is_directory) {
            status = path == NULL ? SPISOR_OUT_OF_MEMORY : holds_no_link(path);
        }
        spisor_memory_release(path);
    }
    spisor_free_directory_listing(&listing);
    return status;
}

/** OK when directory is an absolute real folder holding no link anywhere below it; MALFORMED otherwise. */
static spisor_status check_item_folder(const char *directory) {
    if (directory == NULL || !spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, directory)) {
        return SPISOR_MALFORMED;
    }
    runtime_entry_kind kind = runtime_probe_entry(directory);
    if (kind == RUNTIME_ENTRY_PROBE_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return kind == RUNTIME_ENTRY_DIRECTORY ? holds_no_link(directory) : SPISOR_MALFORMED;
}

/** Reads the item at index's host.json into it and checks it as lay_out_home documents. */
static spisor_status prepare_item(runtime_testing_prepared_home *home, size_t index, const char *directory) {
    runtime_testing_prepared_item *item = &home->items[index];
    int out_of_memory = 0;
    spisor_status folder = check_item_folder(directory);
    if (folder != SPISOR_OK) {
        return folder;
    }
    const char *segments[2] = {directory, "host.json"};
    char *path = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    if (path == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    item->manifest = runtime_read_node_json(path, &out_of_memory);
    spisor_memory_release(path);
    if (out_of_memory) {
        return SPISOR_OUT_OF_MEMORY;
    }
    item->directory = directory;
    item->kind = text_member(item->manifest, "kind");
    item->id = text_member(item->manifest, "id");
    item->version = text_member(item->manifest, "version");
    item->language = text_member(item->manifest, "language");
    item->runtime = text_member(item->manifest, "runtime");
    int shaped = is_item_shaped(home, index, &out_of_memory);
    if (out_of_memory) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (!shaped) {
        return SPISOR_MALFORMED;
    }
    const char *bundle[4] = {home->layout.cache, "bundles", item->id, item->version};
    item->bundle = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, bundle, 4);
    return item->bundle == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
}

/** Takes the argument's staged items into home when its size reaches them, each checked as lay_out_home documents. */
static spisor_status prepare_items(const runtime_testing_home_argument *argument, runtime_testing_prepared_home *home,
                                   spisor_refusal *refusal) {
    int given = spisor_has_shape(argument->size, SPISOR_SHAPE_THROUGH(runtime_testing_home_argument, item_count));
    size_t count = given ? argument->item_count : 0;
    spisor_status status = SPISOR_OK;
    if (count == 0) {
        return SPISOR_OK;
    }
    if (argument->items == NULL) {
        return refuse(refusal, "the items are absent beside a count", ITEM_FIX);
    }
    home->items = spisor_memory_allocate_zeroed(count, sizeof *home->items);
    if (home->items == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    home->item_count = count;
    for (size_t index = 0; status == SPISOR_OK && index < count; index++) {
        status = prepare_item(home, index, argument->items[index]);
    }
    if (status == SPISOR_MALFORMED) {
        return refuse(refusal,
                      "an item is no absolute folder whose host.json names a language-host, interface or host kind, "
                      "an id, a version and a runtime of the three, it holds a link, or it clashes with a layer, "
                      "another item or the registered host",
                      ITEM_FIX);
    }
    return status;
}

static spisor_status check_host(const runtime_testing_home_argument *argument, spisor_refusal *refusal) {
    if (!runtime_registry_is_host_id(argument->host_id)) {
        return refuse(refusal, "the host id is absent or no plain file name", "pass a host id such as test-host");
    }
    if (argument->holder < 0) {
        return refuse(refusal, "the holder is negative", "pass the pid of the holding process, or 0 for none");
    }
    return SPISOR_OK;
}

spisor_status runtime_testing_prepare_home(const runtime_testing_home_argument *argument,
                                           runtime_testing_prepared_home *home, spisor_refusal *refusal) {
    spisor_status status = check_base(argument->base, refusal);
    memset(home, 0, sizeof *home);
    if (status == SPISOR_OK) {
        status = check_host(argument, refusal);
    }
    if (status != SPISOR_OK) {
        return status;
    }
    home->base = argument->base;
    home->host_id = argument->host_id;
    home->holder = argument->holder;
    if (!runtime_testing_layout_of(argument->base, &home->layout)) {
        return SPISOR_OUT_OF_MEMORY;
    }
    status = prepare_installs(argument, home, refusal);
    status = status == SPISOR_OK ? prepare_libraries(argument, home, refusal) : status;
    status = status == SPISOR_OK ? prepare_layers(argument, home, refusal) : status;
    return status == SPISOR_OK ? prepare_items(argument, home, refusal) : status;
}

void runtime_testing_free_prepared_install(runtime_testing_prepared_install *prepared) {
    cJSON_Delete(prepared->manifest);
    cJSON_Delete(prepared->settings);
    spisor_memory_release(prepared->bundle);
    spisor_memory_release(prepared->entry);
    spisor_memory_release(prepared->settings_file);
    memset(prepared, 0, sizeof *prepared);
}

void runtime_testing_free_prepared_home(runtime_testing_prepared_home *home) {
    for (size_t index = 0; index < home->install_count; index++) {
        runtime_testing_free_prepared_install(&home->installs[index]);
    }
    spisor_memory_release(home->installs);
    for (size_t index = 0; index < home->item_count; index++) {
        cJSON_Delete(home->items[index].manifest);
        spisor_memory_release(home->items[index].bundle);
    }
    spisor_memory_release(home->items);
    cJSON_Delete(home->libraries);
    runtime_testing_free_layout(&home->layout);
    memset(home, 0, sizeof *home);
}
