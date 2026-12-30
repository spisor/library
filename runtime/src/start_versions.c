#include "start_versions.h"

#include "config.h"
#include "json_members.h"
#include "platform_key.h"
#include "processes.h"
#include "text_copy.h"
#include "updates.h"

/** {id: version}, what the start runs of its own host; NULL when memory runs out. */
static cJSON *running_of(const char *id, const char *version) {
    cJSON *running = cJSON_CreateObject();
    if (running != NULL && version != NULL && cJSON_AddStringToObject(running, id, version) == NULL) {
        cJSON_Delete(running);
        running = NULL;
    }
    return running;
}

static void remove_run_record(const char *state, const char *id, const cJSON *applied) {
    cJSON *unremoved = NULL;
    runtime_processes_remove_runs(state, id, runtime_json_text(applied, "runRecord"), &unremoved);
    cJSON_Delete(unremoved);
}

/**
 * What updates.apply answers a start of id at the version registration names, or, unless own is NULL, at own, which its
 * program runs already; NULL with *refusal set, or with it NULL when memory runs out.
 */
static cJSON *apply_versions(const runtime_launch_place *place, const char *id, const cJSON *registration,
                             const char *own, cJSON **refusal) {
    *refusal = NULL;
    cJSON *settings =
        runtime_ecosystem_settings_values(runtime_json_text(registration, "home"), place->portable, refusal);
    const char *version = own == NULL ? runtime_json_text(registration, "version") : own;
    cJSON *running = settings == NULL ? NULL : running_of(id, version);
    runtime_updates_apply_request request = {{place->state, place->cache, id, runtime_platform_key()}, settings, NULL,
                                             running, own, NULL};
    cJSON *applied = running == NULL ? NULL : runtime_updates_apply(&request, refusal);
    if (applied != NULL) {
        remove_run_record(place->state, id, applied);
    }
    cJSON_Delete(running);
    cJSON_Delete(settings);
    return applied;
}

/** Keeps the plugins a start runs and the version of id it runs; 0 when memory runs out. */
static int keep_applied(const char *id, cJSON *applied, cJSON **plugins, char **version) {
    const char *applied_version = runtime_json_text(cJSON_GetObjectItemCaseSensitive(applied, "run"), id);
    *plugins = cJSON_DetachItemFromObjectCaseSensitive(applied, "plugins");
    *version = applied_version == NULL ? NULL : spisor_copy_text(applied_version);
    return *plugins != NULL && (applied_version == NULL || *version != NULL);
}

/**
 * @implNote running names the registered version, which a start runs when its references record none, as
 * after they were removed; a scheduled version installed intact still wins.
 */
int runtime_switch_loader_version(const runtime_launch_place *place, const char *id, const cJSON *registration,
                                  cJSON **plugins, char **version, cJSON **refusal) {
    *plugins = NULL;
    *version = NULL;
    cJSON *applied = apply_versions(place, id, registration, NULL, refusal);
    int kept = applied != NULL && keep_applied(id, applied, plugins, version);
    cJSON_Delete(applied);
    return kept;
}

cJSON *runtime_switch_plugin_versions(const runtime_launch_place *place, const char *id, const cJSON *registration,
                                      const char *version, cJSON **refusal) {
    cJSON *applied = apply_versions(place, id, registration, version, refusal);
    cJSON *plugins = cJSON_DetachItemFromObjectCaseSensitive(applied, "plugins");
    cJSON_Delete(applied);
    return plugins;
}
