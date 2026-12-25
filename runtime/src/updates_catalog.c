#include "updates_catalog.h"

#include "active_set.h"
#include "active_versions.h"
#include "catalog.h"
#include "catalog_answer.h"
#include "json_service.h"
#include "plugin_choices.h"

cJSON *runtime_updates_sources(const cJSON *settings, cJSON **refusal) {
    cJSON *empty = cJSON_IsObject(settings) ? NULL : cJSON_CreateObject();
    cJSON *read = cJSON_IsObject(settings) || empty != NULL ? runtime_catalog_sources(empty == NULL ? settings : empty)
                                                            : NULL;
    cJSON *sources = cJSON_DetachItemFromObjectCaseSensitive(read, "sources");
    *refusal = NULL;
    cJSON_Delete(empty);
    cJSON_Delete(read);
    return sources;
}

/** Empties the fetches of resolution unless a plugin may move by itself; 0 when memory runs out. */
static int keep_fetches_alone(cJSON *resolution, const char *cache, const cJSON *catalog) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    cJSON *fetch = cJSON_GetObjectItemCaseSensitive(resolution, "fetch");
    while (!runtime_updates_plugins_alone(set, catalog) && fetch->child != NULL) {
        cJSON_Delete(cJSON_DetachItemViaPointer(fetch, fetch->child));
    }
    cJSON_Delete(set);
    return !out_of_memory;
}

cJSON *runtime_updates_resolve_in(const cJSON *catalog, const cJSON *settings, const cJSON *defaults, const char *cache,
                                  cJSON **refusal) {
    cJSON *candidates = runtime_plugin_candidates(settings, defaults);
    cJSON *versions = candidates == NULL ? NULL : runtime_versions_to_run(cache, candidates, catalog);
    cJSON *resolution = versions == NULL ? NULL : runtime_catalog_resolve(catalog, candidates, versions, "plugin",
                                                                          refusal);
    if (resolution != NULL && !keep_fetches_alone(resolution, cache, catalog)) {
        cJSON_Delete(resolution);
        resolution = NULL;
    }
    cJSON_Delete(versions);
    cJSON_Delete(candidates);
    return resolution;
}

cJSON *runtime_updates_resolve_plugins(const cJSON *settings, const cJSON *defaults, const char *cache, cJSON **catalog,
                                       cJSON **refusal) {
    cJSON *sources = runtime_updates_sources(settings, refusal);
    *catalog = sources == NULL ? NULL : runtime_catalog_current(sources, cache, refusal);
    cJSON *plugins = *catalog == NULL ? NULL : runtime_updates_resolve_in(*catalog, settings, defaults, cache, refusal);
    if (plugins == NULL) {
        cJSON_Delete(*catalog);
        *catalog = NULL;
    }
    cJSON_Delete(sources);
    return plugins;
}

cJSON *runtime_updates_check_source(const cJSON *source, const char *cache, const char *now, double interval_hours,
                                    cJSON **refusal) {
    runtime_catalog_check_request request = {source, cache, now, interval_hours};
    cJSON *answer = runtime_catalog_check(&request, refusal);
    cJSON_DeleteItemFromObjectCaseSensitive(answer, "catalog");
    return answer;
}

const cJSON *runtime_updates_item(const cJSON *catalog, const char *id) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(catalog, "items"), id);
    return cJSON_IsObject(item) ? item : NULL;
}

int runtime_updates_lists(const cJSON *catalog, const char *id, const char *version) {
    const cJSON *versions = cJSON_GetObjectItemCaseSensitive(runtime_updates_item(catalog, id), "versions");
    return cJSON_IsObject(versions) && cJSON_GetObjectItemCaseSensitive(versions, version) != NULL;
}
