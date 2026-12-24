#include "action_manifest.h"

#include "cache_locate.h"
#include "cache_refusal.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "node_json_file.h"
#include "places.h"
#include "ready_entries.h"
#include "registry.h"

/** {id: version} of plugin alone; NULL when memory runs out. */
static cJSON *only(const char *plugin, const char *version) {
    cJSON *plugins = cJSON_CreateObject();
    if (plugins != NULL && version != NULL && cJSON_AddStringToObject(plugins, plugin, version) == NULL) {
        cJSON_Delete(plugins);
        plugins = NULL;
    }
    return plugins;
}

static cJSON *not_run_refusal(const char *host_id, const char *plugin) {
    const char *parts[4] = {plugin, " is not among the plugins ", host_id, " runs"};
    return runtime_cache_refusal(parts, 4, "enable the plugin in the loader's settings and install it, then try again");
}

static cJSON *unreadable_refusal(const char *plugin, const char *manifest) {
    const char *parts[4] = {"the manifest ", manifest, " cannot be read, which declares the actions of ", plugin};
    return runtime_cache_refusal(parts, 4, RUNTIME_REINSTALL_FIX);
}

cJSON *runtime_manifest_among(const char *cache, const cJSON *plugins, const char *host_id, const char *plugin,
                              cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *wanted = only(plugin, runtime_json_text(plugins, plugin));
    cJSON *located = wanted == NULL ? NULL : runtime_cache_locate_plugins(cache, wanted);
    const cJSON *found = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(located, "located"), 0);
    const char *manifest = runtime_json_text(found, "manifest");
    cJSON *description = manifest == NULL ? NULL : runtime_read_node_json(manifest, &out_of_memory);
    if (description != NULL && !runtime_read_ready_entries(description, manifest, refusal)) {
        cJSON_Delete(description);
        description = NULL;
    } else if (located != NULL && description == NULL && !out_of_memory) {
        *refusal = manifest == NULL ? not_run_refusal(host_id, plugin) : unreadable_refusal(plugin, manifest);
    }
    cJSON_Delete(located);
    cJSON_Delete(wanted);
    return description;
}

cJSON *runtime_installed_manifest(const cJSON *environment, const char *host_id, const char *plugin, cJSON **refusal) {
    runtime_loader_layers layers;
    cJSON *places = runtime_places_of_environment(environment, refusal);
    cJSON *description = NULL;
    if (places != NULL && runtime_read_loader_layers(places, host_id, &layers, refusal)) {
        description = runtime_manifest_among(runtime_json_text(places, "cache"), layers.plugins, host_id, plugin, refusal);
        runtime_free_loader_layers(&layers);
    }
    cJSON_Delete(places);
    return description;
}
