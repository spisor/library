#include "install_settings.h"
#include "required_plugins.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "refusal_json.h"
#include "catalog.h"
#include "config.h"
#include "install_support.h"
#include "json_service.h"
#include "paths.h"
#include "spisor/path.h"
#include "json_members.h"

#define SOURCES_KEY "catalog.sources"

/**
 * @implNote Never created: settings read through it come from the portable layer alone, since the
 * settings functions always read some home.
 */
#define NO_HOME "portable-layer-only"

cJSON *runtime_install_settings_values(const runtime_install_settings *settings, int application, int portable,
                                       cJSON **refusal) {
    const char *segments[2] = {settings->state, NO_HOME};
    char *no_home = application ? NULL : spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    cJSON *values = NULL;
    *refusal = NULL;
    if (application || no_home != NULL) {
        values = runtime_ecosystem_settings_values(application ? settings->home : no_home,
                                                   portable ? settings->portable : NULL, refusal);
    }
    spisor_memory_release(no_home);
    return values;
}

int runtime_install_settings_set(const runtime_install_settings *settings, const char *key, cJSON *value,
                                 const char *layer, cJSON **refusal) {
    uint32_t chosen = strcmp(layer, "portable") == 0 ? RUNTIME_SETTINGS_LAYER_PORTABLE
                                                     : RUNTIME_SETTINGS_LAYER_APPLICATION;
    int written = value != NULL &&
                  runtime_set_ecosystem_setting(settings->home, settings->portable, key, value, chosen, refusal);
    cJSON_Delete(value);
    return written;
}

int runtime_install_enable_plugin(const runtime_install_settings *settings, const char *id, const char *layer,
                                  cJSON **refusal) {
    char *key = runtime_plugin_enabled_key(id);
    int enabled = key != NULL && runtime_install_settings_set(settings, key, cJSON_CreateTrue(), layer, refusal);
    spisor_memory_release(key);
    return enabled;
}

static cJSON *enabled_plugins(const cJSON *ids) {
    cJSON *plugins = cJSON_CreateObject();
    for (const cJSON *id = plugins == NULL ? NULL : ids->child; id != NULL; id = id->next) {
        cJSON *choice = cJSON_AddObjectToObject(plugins, id->valuestring);
        if (choice == NULL || cJSON_AddTrueToObject(choice, "enabled") == NULL) {
            cJSON_Delete(plugins);
            return NULL;
        }
    }
    return plugins;
}

int runtime_install_enable_plugins(const runtime_install_settings *settings, const cJSON *ids, const char *layer,
                                   const runtime_config_condition *condition, cJSON **refusal) {
    uint32_t chosen = strcmp(layer, "portable") == 0 ? RUNTIME_SETTINGS_LAYER_PORTABLE
                                                     : RUNTIME_SETTINGS_LAYER_APPLICATION;
    cJSON *plugins = enabled_plugins(ids);
    *refusal = NULL;
    int enabled = plugins != NULL && runtime_merge_ecosystem_setting(settings->home, settings->portable, "plugins",
                                                                     plugins, chosen, condition, refusal);
    cJSON_Delete(plugins);
    return enabled;
}

/** The catalog.sources list values carry, or NULL when they carry none. */
static const cJSON *listed_in(const cJSON *values) {
    const cJSON *sources = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(values, "catalog"), "sources");
    return cJSON_IsArray(sources) ? sources : NULL;
}

static int same_source(const cJSON *left, const cJSON *right) {
    const char *kind = runtime_json_text(left, "kind");
    const char *member = kind != NULL && strcmp(kind, "local") == 0 ? "path" : "url";
    const char *left_value = runtime_json_text(left, member);
    const char *right_value = runtime_json_text(right, member);
    return kind != NULL && runtime_json_text(right, "kind") != NULL &&
           strcmp(kind, runtime_json_text(right, "kind")) == 0 && left_value != NULL && right_value != NULL &&
           strcmp(left_value, right_value) == 0;
}

/** The sources entries name, as catalog.sources reads a list; NULL when memory runs out. */
static cJSON *read_sources(const cJSON *entries) {
    cJSON *settings = cJSON_CreateObject();
    cJSON *catalog = settings == NULL ? NULL : cJSON_AddObjectToObject(settings, "catalog");
    cJSON *read = catalog == NULL || !runtime_install_copy_into(catalog, "sources", entries)
                      ? NULL
                      : runtime_catalog_sources(settings);
    cJSON *sources = cJSON_DetachItemFromObjectCaseSensitive(read, "sources");
    cJSON_Delete(read);
    cJSON_Delete(settings);
    return sources;
}

/** Whether entry alone names source; -1 when memory runs out. */
static int is_entry_of(const cJSON *entry, const cJSON *source) {
    cJSON *alone = cJSON_CreateArray();
    cJSON *copy = cJSON_Duplicate(entry, 1);
    if (alone == NULL || copy == NULL || !cJSON_AddItemToArray(alone, copy)) {
        cJSON_Delete(copy);
        cJSON_Delete(alone);
        return -1;
    }
    cJSON *read = read_sources(alone);
    int is_entry = read == NULL ? -1 : same_source(read->child, source);
    cJSON_Delete(read);
    cJSON_Delete(alone);
    return is_entry;
}

/** source, then every entry that does not name it; NULL when memory runs out. */
static cJSON *with_first(const cJSON *entries, const cJSON *source) {
    cJSON *sources = cJSON_CreateArray();
    cJSON *first = cJSON_Duplicate(source, 1);
    int built = sources != NULL && first != NULL && cJSON_AddItemToArray(sources, first);
    if (!built) {
        cJSON_Delete(first);
    }
    const cJSON *entry;
    cJSON_ArrayForEach(entry, entries) {
        int is_source = built ? is_entry_of(entry, source) : -1;
        cJSON *copy = is_source == 0 ? cJSON_Duplicate(entry, 1) : NULL;
        built = is_source == 1 || (copy != NULL && cJSON_AddItemToArray(sources, copy));
        if (!built) {
            cJSON_Delete(copy);
            break;
        }
    }
    if (!built) {
        cJSON_Delete(sources);
        return NULL;
    }
    return sources;
}

static int put_first(const runtime_install_settings *settings, const char *layer, const cJSON *base,
                     const cJSON *source, cJSON **refusal) {
    return runtime_install_settings_set(settings, SOURCES_KEY, with_first(base, source), layer, refusal);
}

static int is_local(const cJSON *source) {
    const char *kind = runtime_json_text(source, "kind");
    return kind != NULL && strcmp(kind, "local") == 0;
}

/** Records one source given the merged list and each layer's own list (NULL when it has none). */
static int record_one(const runtime_install_settings *settings, const cJSON *source, const cJSON *merged,
                      const cJSON *application, const cJSON *portable, cJSON **refusal) {
    cJSON *empty = cJSON_CreateArray();
    int recorded = empty != NULL;
    if (recorded && is_local(source)) {
        recorded = put_first(settings, "application", application != NULL ? application : merged, source, refusal);
    } else if (recorded) {
        recorded = put_first(settings, "portable", portable != NULL ? portable : empty, source, refusal) &&
                   (application == NULL || put_first(settings, "application", application, source, refusal));
    }
    cJSON_Delete(empty);
    return recorded;
}

static int record_source(const runtime_install_settings *settings, const cJSON *source, cJSON **refusal) {
    cJSON *merged = runtime_install_settings_values(settings, 1, 1, refusal);
    cJSON *application = merged == NULL ? NULL : runtime_install_settings_values(settings, 1, 0, refusal);
    cJSON *portable = application == NULL ? NULL : runtime_install_settings_values(settings, 0, 1, refusal);
    cJSON *empty = cJSON_CreateArray();
    const cJSON *merged_list = listed_in(merged);
    int recorded = portable != NULL && empty != NULL &&
                   record_one(settings, source, merged_list == NULL ? empty : merged_list, listed_in(application),
                              listed_in(portable), refusal);
    cJSON_Delete(empty);
    cJSON_Delete(portable);
    cJSON_Delete(application);
    cJSON_Delete(merged);
    return recorded;
}

/** Whether the merged settings list sources first, in their order; -1 with *refusal set, or NULL out of memory. */
static int are_first(const runtime_install_settings *settings, const cJSON *sources, cJSON **refusal) {
    cJSON *merged = runtime_install_settings_values(settings, 1, 1, refusal);
    cJSON *empty = cJSON_CreateArray();
    const cJSON *entries = listed_in(merged);
    cJSON *read = merged == NULL || empty == NULL ? NULL : read_sources(entries == NULL ? empty : entries);
    const cJSON *listed = read == NULL ? NULL : read->child;
    int first = read == NULL ? -1 : 1;
    const cJSON *source;
    cJSON_ArrayForEach(source, sources) {
        first = first == 1 ? listed != NULL && same_source(listed, source) : first;
        listed = listed == NULL ? NULL : listed->next;
    }
    cJSON_Delete(read);
    cJSON_Delete(empty);
    cJSON_Delete(merged);
    return first;
}

int runtime_install_record_sources(const runtime_install_settings *settings, const cJSON *sources, cJSON **refusal) {
    int first = are_first(settings, sources, refusal);
    int recorded = first != -1;
    for (int index = cJSON_GetArraySize(sources) - 1; first == 0 && recorded && index >= 0; index--) {
        recorded = record_source(settings, cJSON_GetArrayItem(sources, index), refusal);
    }
    return recorded;
}
