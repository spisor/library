#include "active_versions.h"

#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "json_members.h"
#include "json_service.h"
#include "plugin_choices.h"
#include "version_map.h"

static int lists(const cJSON *versions, const char *version) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, versions) {
        if (strcmp(entry->valuestring, version) == 0) {
            return 1;
        }
    }
    return 0;
}

static int add_version(cJSON *active, const char *id, const char *version) {
    cJSON *versions = cJSON_GetObjectItemCaseSensitive(active, id);
    versions = versions != NULL ? versions : cJSON_AddArrayToObject(active, id);
    if (versions == NULL) {
        return 0;
    }
    return lists(versions, version) || cJSON_AddItemToArray(versions, cJSON_CreateString(version));
}

/** Adds version, NULL for none, when it is installed; 0 when memory runs out. */
static int add_installed(cJSON *active, const char *cache, const char *id, const char *version) {
    int out_of_memory = 0;
    int installed = version != NULL && runtime_bundle_is_sized(cache, id, version, &out_of_memory);
    return !out_of_memory && (!installed || add_version(active, id, version));
}

static const cJSON *item_in(const cJSON *catalog, const char *id) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog, "items"), id);
}

static int is_plugin(const cJSON *item) {
    const char *kind = runtime_json_text(item, "kind");
    return kind != NULL && strcmp(kind, "plugin") == 0;
}

const cJSON *runtime_item_ahead_of(const cJSON *set, const cJSON *catalog) {
    const cJSON *item;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(catalog, "items")) {
        const char *held = runtime_active_version(set, item->string);
        const char *latest = runtime_json_text(item, "latest");
        if (!is_plugin(item) && held != NULL && latest != NULL && strcmp(held, latest) != 0) {
            return item;
        }
    }
    return NULL;
}

int runtime_updates_plugins_alone(const cJSON *set, const cJSON *catalog) {
    return runtime_item_ahead_of(set, catalog) == NULL;
}

static int add_active(cJSON *active, const char *cache, const cJSON *set) {
    const cJSON *item;
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(set, "items")) {
        int out_of_memory = 0;
        int held = runtime_holds_active_bundle(cache, set, item->string, &out_of_memory);
        if (out_of_memory || (held && !add_version(active, item->string, runtime_active_version(set, item->string)))) {
            return 0;
        }
    }
    return 1;
}

/** Adds of each candidate the version pinned and, with `alone`, the one the catalog lists as its latest. */
static int add_chosen(cJSON *active, const char *cache, const cJSON *candidates, const cJSON *catalog, int alone) {
    int added = 1;
    const cJSON *candidate;
    cJSON_ArrayForEach(candidate, candidates) {
        const char *id = runtime_json_text(candidate, "id");
        const cJSON *item = item_in(catalog, id);
        added = added && add_installed(active, cache, id, runtime_json_text(candidate, "pin")) &&
                (!alone || !is_plugin(item) || add_installed(active, cache, id, runtime_json_text(item, "latest")));
    }
    return added;
}

cJSON *runtime_active_versions(const char *cache, const cJSON *settings, const cJSON *catalog) {
    cJSON *candidates = runtime_plugin_candidates(settings, NULL);
    cJSON *active = candidates == NULL ? NULL : runtime_versions_to_run(cache, candidates, catalog);
    cJSON_Delete(candidates);
    return active;
}

cJSON *runtime_versions_to_run(const char *cache, const cJSON *candidates, const cJSON *catalog) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *active = out_of_memory ? NULL : cJSON_CreateObject();
    if (active != NULL && (!add_active(active, cache, set) ||
                           !add_chosen(active, cache, candidates, catalog, runtime_updates_plugins_alone(set,
                                                                                                         catalog)))) {
        cJSON_Delete(active);
        active = NULL;
    }
    cJSON_Delete(set);
    return active;
}

const char *runtime_first_version(const cJSON *versions, const char *id) {
    return cJSON_GetStringValue(cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(versions, id), 0));
}
