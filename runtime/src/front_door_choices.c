#include "front_door_choices.h"

#include <string.h>

#include "active_versions.h"
#include "cache_locate.h"
#include "catalog_semver.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "node_json_file.h"
#include "plugin_choices.h"

static cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int is_required(const cJSON *standard, const char *id) {
    const cJSON *required;
    cJSON_ArrayForEach(required, member(standard, "plugins")) {
        if (cJSON_IsString(required) && strcmp(required->valuestring, id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** The pin when a start may run it, else the newest it may; NULL for none. */
static const char *version_to_run(const cJSON *versions, const char *pin) {
    const char *newest = NULL;
    const cJSON *version;
    cJSON_ArrayForEach(version, versions) {
        if (pin != NULL && strcmp(version->valuestring, pin) == 0) {
            return pin;
        }
        if (newest == NULL || runtime_catalog_compare_versions(version->valuestring, newest) > 0) {
            newest = version->valuestring;
        }
    }
    return newest;
}

/** Whether the manifest of plugin id at version declares it a front door; 0 with *out_of_memory set out of memory. */
static int is_front_door(const char *cache, const char *id, const char *version, int *out_of_memory) {
    cJSON *plugin = cJSON_CreateObject();
    cJSON *located = plugin == NULL || cJSON_AddStringToObject(plugin, id, version) == NULL
                         ? NULL
                         : runtime_cache_locate_plugins(cache, plugin);
    const char *path = runtime_json_text(cJSON_GetArrayItem(member(located, "located"), 0), "manifest");
    int out_of_memory_reading = 0;
    cJSON *manifest = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory_reading);
    int declares = cJSON_IsObject(member(manifest, "frontDoor"));
    *out_of_memory = located == NULL || out_of_memory_reading;
    cJSON_Delete(manifest);
    cJSON_Delete(located);
    cJSON_Delete(plugin);
    return declares;
}

/** Drops from settings the choice of each candidate that is another loader's front door; 0 when memory runs out. */
static int drop_front_doors(cJSON *settings, const cJSON *candidates, const cJSON *standard, const cJSON *installed,
                            const char *cache) {
    const cJSON *candidate;
    cJSON_ArrayForEach(candidate, candidates) {
        const char *id = runtime_json_text(candidate, "id");
        const char *version = is_required(standard, id)
                                  ? NULL
                                  : version_to_run(member(installed, id), runtime_json_text(candidate, "pin"));
        int out_of_memory = 0;
        if (version != NULL && is_front_door(cache, id, version, &out_of_memory)) {
            cJSON *choice = member(member(settings, "plugins"), id);
            cJSON_DeleteItemFromObjectCaseSensitive(choice, "enabled");
            out_of_memory = cJSON_AddTrueToObject(choice, RUNTIME_LEFT_OUT) == NULL;
        }
        if (out_of_memory) {
            return 0;
        }
    }
    return 1;
}

cJSON *runtime_settings_of_standard(const cJSON *settings, const cJSON *standard, const char *cache) {
    cJSON *own = cJSON_IsObject(settings) ? cJSON_Duplicate(settings, 1) : cJSON_CreateObject();
    if (own == NULL || !cJSON_IsArray(member(standard, "plugins"))) {
        return own;
    }
    cJSON *candidates = runtime_plugin_candidates(own, NULL);
    cJSON *installed = candidates == NULL ? NULL : runtime_active_versions(cache, own, NULL);
    if (installed == NULL || !drop_front_doors(own, candidates, standard, installed, cache)) {
        cJSON_Delete(own);
        own = NULL;
    }
    cJSON_Delete(installed);
    cJSON_Delete(candidates);
    return own;
}

cJSON *runtime_settings_of_loader(const cJSON *settings, const char *cache, const char *host_id, const char *version) {
    int out_of_memory = 0;
    cJSON *standard = runtime_loader_standard(cache, host_id, version, &out_of_memory);
    cJSON *own = out_of_memory ? NULL : runtime_settings_of_standard(settings, standard, cache);
    cJSON_Delete(standard);
    return own;
}
