#include "hosts_layers.h"
#include "allocation.h"

#include <string.h>

#include "boot.h"
#include "cache_folders.h"
#include "refusal_json.h"
#include "catalog.h"
#include "config.h"
#include "front_door_choices.h"
#include "text_copy.h"
#include "install_run.h"
#include "json_service.h"
#include "node_json_file.h"
#include "paths.h"
#include "registry.h"
#include "updates_catalog.h"
#include "json_members.h"
#include "host_path.h"

char *runtime_language_host_id(const char *language) {
    const char *parts[2] = {language, "-host"};
    return spisor_joined_text(parts, 2);
}

const cJSON *runtime_language_host_item(const cJSON *catalog, const char *language, int *out_of_memory) {
    char *id = runtime_language_host_id(language);
    const cJSON *item = id == NULL ? NULL : runtime_updates_item(catalog, id);
    const char *kind = runtime_json_text(item, "kind");
    *out_of_memory = id == NULL;
    spisor_memory_release(id);
    return kind != NULL && strcmp(kind, "language-host") == 0 ? item : NULL;
}

cJSON *runtime_unhosted_language_refusal(const char *language) {
    char *id = runtime_language_host_id(language);
    const char *parts[5] = {"plugins written in ", language, " have no host: no catalog source lists ", id,
                            ", the language-host item that runs them"};
    const char *fix_parts[4] = {"add a catalog source listing ", id, ", or disable the plugins written in ", language};
    char *fix = id == NULL ? NULL : spisor_joined_text(fix_parts, 4);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 5, fix);
    spisor_memory_release(fix);
    spisor_memory_release(id);
    return refusal;
}

cJSON *runtime_layer_hint(const char *cache, const char *layer_id, cJSON **refusal) {
    cJSON *read = runtime_boot_read(cache, layer_id, refusal);
    cJSON *hint = cJSON_DetachItemFromObjectCaseSensitive(read, "hint");
    cJSON_Delete(read);
    if (read != NULL && runtime_json_text(hint, "host") == NULL) {
        const char *parts[5] = {"no ", layer_id, " version is recorded in ", cache,
                                ", which runs the plugins the loader's settings enable"};
        *refusal = spisor_refusal_json(parts, 5, RUNTIME_REINSTALL_FIX);
        cJSON_Delete(hint);
        hint = NULL;
    }
    return hint;
}

const char *runtime_plugin_language(const cJSON *catalog, const char *id) {
    const cJSON *item = runtime_updates_item(catalog, id);
    const char *kind = runtime_json_text(item, "kind");
    return kind != NULL && strcmp(kind, "plugin") == 0 ? runtime_json_text(item, "language") : NULL;
}

cJSON *runtime_loader_standard(const char *cache, const char *host_id, const char *version, int *out_of_memory) {
    const char *segments[5] = {cache, "bundles", host_id, version, "host.json"};
    char *file = version == NULL ? NULL : runtime_joined_segments(segments, 5);
    cJSON *standard = file == NULL ? NULL : runtime_read_node_json(file, out_of_memory);
    *out_of_memory = *out_of_memory || (version != NULL && file == NULL);
    spisor_memory_release(file);
    return standard;
}

int runtime_names_plugin_in(const cJSON *catalog, const cJSON *plugins, const char *language) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        const char *written = runtime_plugin_language(catalog, plugin->string);
        if (written != NULL && strcmp(written, language) == 0) {
            return 1;
        }
    }
    return 0;
}

char *runtime_run_identity(const char *host_id, const char *language, const char *front_door) {
    const char *parts[3] = {host_id, ".", language};
    return spisor_joined_text(parts, front_door == NULL || strcmp(front_door, language) == 0 ? 1 : 3);
}

/**
 * spisor-host's settings values, *unread then the refusal of a file that cannot be read, NULL for none; NULL when it is
 * not registered usably, with *refusal set when its home is no full path, and with *out_of_memory set when memory runs out.
 */
static cJSON *ecosystem_settings(const char *state, const char *portable, cJSON **unread, int *out_of_memory,
                                 cJSON **refusal) {
    cJSON *unregistered = NULL;
    runtime_settings_doubt doubt = {NULL, 0};
    cJSON *registration = runtime_usable_registration(state, RUNTIME_ECOSYSTEM_HOST_ID, &unregistered);
    const char *home = runtime_json_text(registration, "home");
    cJSON *settings = registration == NULL ? NULL : runtime_ecosystem_settings_or_doubt(home, portable, &doubt);
    int is_refused = settings == NULL && doubt.refusal != NULL;
    *out_of_memory = registration == NULL ? unregistered == NULL : settings == NULL && !is_refused;
    *refusal = is_refused ? doubt.refusal : NULL;
    *unread = doubt.is_unreadable ? doubt.refusal : NULL;
    if (!is_refused && !doubt.is_unreadable) {
        cJSON_Delete(doubt.refusal);
    }
    cJSON_Delete(unregistered);
    cJSON_Delete(registration);
    return settings;
}

/**
 * The catalog sources of a host's layers, as catalog.sources answers them, *unread as ecosystem_settings sets it; NULL
 * with *refusal set, or with it NULL when memory runs out.
 *
 * @implNote install records a catalog source in spisor-host's own layer, which no other host reads, so a loader's own
 * settings name no catalog and no plugin would read as written in any language; updates' run lends that source to a
 * loader's check for the same reason.
 */
static cJSON *layer_sources(const char *state, const char *portable, const cJSON *settings, cJSON **unread,
                            cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *ecosystem = ecosystem_settings(state, portable, unread, &out_of_memory, refusal);
    int is_refused = *refusal != NULL;
    cJSON *sources = out_of_memory || is_refused
                         ? NULL
                         : runtime_updates_sources(ecosystem == NULL ? settings : ecosystem, refusal);
    cJSON_Delete(ecosystem);
    return sources;
}

cJSON *runtime_unready_settings(const char *state, const char *home, const char *portable, int *out_of_memory) {
    runtime_settings_doubt doubt;
    cJSON *unread = NULL;
    cJSON *refused = NULL;
    cJSON *own = runtime_ecosystem_settings_or_doubt(home, portable, &doubt);
    *out_of_memory = own == NULL && doubt.refusal == NULL;
    if (own != NULL && !doubt.is_unreadable) {
        cJSON_Delete(ecosystem_settings(state, portable, &unread, out_of_memory, &refused));
    }
    cJSON_Delete(own);
    if (unread != NULL || refused != NULL) {
        cJSON_Delete(doubt.refusal);
        return unread != NULL ? unread : refused;
    }
    return doubt.refusal;
}

static cJSON *settings_of(const cJSON *registration, const char *portable, cJSON **refusal) {
    const char *home = runtime_json_text(registration, "home");
    int failed = 0;
    if (!runtime_is_usable_home(home)) {
        *refusal = runtime_refusal(RUNTIME_UNUSABLE_HOME_MESSAGE, RUNTIME_UNUSABLE_HOME_FIX);
        return NULL;
    }
    return runtime_read_ecosystem_settings(home, NULL, portable, &failed);
}

/** A refusal of a loader whose first required plugin the catalog lists in no language; NULL when memory runs out. */
static cJSON *doorless_refusal(const char *plugin) {
    const char *parts[2] = {plugin, ", the first plugin the loader requires, is listed in no catalog source as a "
                                    "plugin, so no language can hold the loader's front door"};
    const char *fix_parts[3] = {"add a catalog source listing ", plugin, ", then install the loader again"};
    char *fix = spisor_joined_text(fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : spisor_refusal_json(parts, 2, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** A refusal of a loader requiring no plugin whose plugins are written in first and second; NULL out of memory. */
static cJSON *two_doors_refusal(const char *first, const char *second) {
    const char *parts[5] = {"the loader requires no plugin, and the plugins its settings enable are written in ",
                            first, " and ", second, ", so no one language holds its front door"};
    return spisor_refusal_json(parts, 5, "require the plugin that holds the front door in the loader's standard, or "
                                           "enable plugins of one language only, then install the loader again");
}

/** @implNote Settings that cannot be read name no catalog source either, so the plugin is only blamed when they can. */
static cJSON *no_door_refusal(const runtime_loader_layers *layers, const char *plugin) {
    cJSON *unread = NULL;
    if (layers->unread != NULL) {
        return cJSON_Duplicate(layers->unread, 1);
    }
    cJSON *settings = runtime_sure_ecosystem_settings(runtime_json_text(layers->registration, "home"), layers->portable,
                                                      &unread);
    cJSON *refusal = settings == NULL ? unread : doorless_refusal(plugin);
    cJSON_Delete(settings);
    return refusal;
}

int runtime_read_front_door(runtime_loader_layers *layers, cJSON **refusal) {
    const cJSON *required = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(layers->standard, "plugins"), 0);
    const cJSON *plugin;
    if (cJSON_IsString(required)) {
        layers->front_door = runtime_plugin_language(layers->catalog, required->valuestring);
        *refusal = layers->front_door == NULL ? no_door_refusal(layers, required->valuestring) : NULL;
        return layers->front_door != NULL;
    }
    cJSON_ArrayForEach(plugin, layers->plugins) {
        const char *language = runtime_plugin_language(layers->catalog, plugin->string);
        if (language != NULL && layers->front_door != NULL && strcmp(language, layers->front_door) != 0) {
            *refusal = two_doors_refusal(layers->front_door, language);
            return 0;
        }
        layers->front_door = language == NULL ? layers->front_door : language;
    }
    return 1;
}

/**
 * The settings of the loader layers are read of, as its standard reads them, from given, or read when that is NULL; NULL
 * as settings_of refuses.
 */
static cJSON *own_settings(const cJSON *places, const cJSON *given, const runtime_loader_layers *layers,
                           cJSON **refusal) {
    cJSON *read = given != NULL ? NULL : settings_of(layers->registration, runtime_json_text(places, "portable"), refusal);
    const cJSON *settings = given != NULL ? given : read;
    cJSON *own = settings == NULL ? NULL
                                  : runtime_settings_of_standard(settings, layers->standard,
                                                                 runtime_json_text(places, "cache"));
    cJSON_Delete(read);
    return own;
}

int runtime_read_loader_layers(const cJSON *places, const char *host_id, runtime_loader_layers *layers,
                               cJSON **refusal) {
    return runtime_read_loader_layers_by(places, host_id, NULL, layers, refusal);
}

int runtime_read_loader_layers_by(const cJSON *places, const char *host_id, const cJSON *settings,
                                  runtime_loader_layers *layers, cJSON **refusal) {
    const char *cache = runtime_json_text(places, "cache");
    cJSON *resolving = NULL;
    int out_of_memory = 0;
    memset(layers, 0, sizeof *layers);
    *refusal = NULL;
    layers->portable = runtime_json_text(places, "portable");
    layers->registration = runtime_usable_registration(runtime_json_text(places, "state"), host_id, refusal);
    layers->standard = runtime_loader_standard(cache, host_id, runtime_json_text(layers->registration, "version"),
                                               &out_of_memory);
    layers->settings = layers->registration == NULL || out_of_memory ? NULL : own_settings(places, settings, layers, refusal);
    layers->resolved = layers->settings == NULL
                           ? NULL
                           : runtime_updates_resolve_plugins(layers->settings, NULL, cache, &resolving, refusal);
    cJSON_Delete(resolving);
    layers->plugins = cJSON_GetObjectItemCaseSensitive(layers->resolved, "run");
    layers->sources = layers->resolved == NULL
                          ? NULL
                          : layer_sources(runtime_json_text(places, "state"), runtime_json_text(places, "portable"),
                                          layers->settings, &layers->unread, refusal);
    layers->catalog = layers->sources == NULL ? NULL
                                              : runtime_catalog_current_counted(layers->sources, cache,
                                                                                &layers->yielding, refusal);
    if (layers->catalog == NULL) {
        runtime_free_loader_layers(layers);
        return 0;
    }
    return 1;
}

/** settings with plugin enabled, whatever they said of it before; NULL when memory runs out. */
static cJSON *settings_enabling(const cJSON *settings, const char *plugin) {
    cJSON *enabling = cJSON_Duplicate(settings, 1);
    cJSON *choices = cJSON_GetObjectItemCaseSensitive(enabling, "plugins");
    choices = choices != NULL || enabling == NULL ? choices : cJSON_AddObjectToObject(enabling, "plugins");
    cJSON *choice = cJSON_GetObjectItemCaseSensitive(choices, plugin);
    choice = choice != NULL || choices == NULL ? choice : cJSON_AddObjectToObject(choices, plugin);
    cJSON_DeleteItemFromObjectCaseSensitive(choice, "enabled");
    if (choice == NULL || cJSON_AddTrueToObject(choice, "enabled") == NULL) {
        cJSON_Delete(enabling);
        return NULL;
    }
    return enabling;
}

int runtime_version_once_enabled(const cJSON *places, const runtime_loader_layers *layers, const char *plugin,
                                 char **version, cJSON **refusal) {
    cJSON *catalog = NULL;
    cJSON *settings = settings_enabling(layers->settings, plugin);
    *refusal = NULL;
    *version = NULL;
    cJSON *resolved = settings == NULL ? NULL
                                       : runtime_updates_resolve_plugins(settings, NULL, runtime_json_text(places, "cache"),
                                                                         &catalog, refusal);
    const char *running = runtime_json_text(cJSON_GetObjectItemCaseSensitive(resolved, "run"), plugin);
    *version = running == NULL ? NULL : spisor_copy_text(running);
    int is_told = resolved != NULL && (running == NULL || *version != NULL);
    cJSON_Delete(resolved);
    cJSON_Delete(catalog);
    cJSON_Delete(settings);
    return is_told;
}

char *runtime_read_run_identity(const cJSON *places, const char *host_id, const char *language) {
    runtime_loader_layers layers;
    cJSON *refusal = NULL;
    char *identity = NULL;
    if (runtime_read_loader_layers(places, host_id, &layers, &refusal)) {
        identity = runtime_read_front_door(&layers, &refusal)
                       ? runtime_run_identity(host_id, language, layers.front_door)
                       : NULL;
        runtime_free_loader_layers(&layers);
    }
    cJSON_Delete(refusal);
    return identity;
}

void runtime_free_loader_layers(runtime_loader_layers *layers) {
    cJSON_Delete(layers->registration);
    cJSON_Delete(layers->settings);
    cJSON_Delete(layers->sources);
    cJSON_Delete(layers->unread);
    cJSON_Delete(layers->catalog);
    cJSON_Delete(layers->resolved);
    cJSON_Delete(layers->standard);
    memset(layers, 0, sizeof *layers);
}

int runtime_runs_inside_application(const cJSON *standard) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(standard, "application");
    const cJSON *entry = cJSON_GetObjectItemCaseSensitive(application, "entry");
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "runsInProcess"));
}
