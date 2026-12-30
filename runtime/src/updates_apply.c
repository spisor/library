#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "allocation.h"
#include "cache_installed.h"
#include "refusal_json.h"
#include "front_door_choices.h"
#include "host_references.h"
#include "json_service.h"
#include "plugin_choices.h"
#include "run_records.h"
#include "catalog.h"
#include "updates_catalog.h"
#include "updates.h"
#include "updates_target.h"
#include "version_map.h"

/** What a start resolved before it takes the lock: the set in use, the merged catalog and its plugins' {run, fetch}. */
typedef struct start_plan {
    cJSON *set;
    cJSON *catalog;
    cJSON *plugins;
} start_plan;

/**
 * What a start records: its references, the plugin versions it runs, and what it could not record without that stopping
 * the start.
 */
typedef struct start_record {
    runtime_host_references references;
    cJSON *plugins;
    cJSON *unrecorded;
} start_record;

static void free_plan(start_plan *plan) {
    cJSON_Delete(plan->set);
    cJSON_Delete(plan->catalog);
    cJSON_Delete(plan->plugins);
}

static const cJSON *running_of(const runtime_updates_apply_request *request) {
    const cJSON *running = request->running;
    return cJSON_IsObject(running) ? running : NULL;
}

static int plan_start(const runtime_updates_apply_request *request, start_plan *plan, cJSON **refusal) {
    const runtime_updates_target *target = &request->target;
    int out_of_memory = 0;
    plan->set = runtime_read_active_set(target->cache, &out_of_memory);
    if (out_of_memory) {
        return 0;
    }
    cJSON *settings = runtime_settings_of_registered(request->settings, target->state, target->host_id, target->cache);
    plan->plugins = settings == NULL ? NULL
                                     : runtime_updates_resolve_plugins(settings, request->defaults, target->cache,
                                                                       &plan->catalog, refusal);
    cJSON_Delete(settings);
    return plan->plugins != NULL;
}

static int start_references(const runtime_host_references *recorded, start_record *record) {
    record->references.next = cJSON_Duplicate(recorded->next, 1);
    record->references.rollback = cJSON_CreateObject();
    record->references.run = cJSON_CreateObject();
    record->references.rolled_back_from =
        recorded->rolled_back_from == NULL ? NULL : cJSON_Duplicate(recorded->rolled_back_from, 1);
    return record->references.next != NULL && record->references.rollback != NULL &&
           record->references.run != NULL &&
           (recorded->rolled_back_from == NULL || record->references.rolled_back_from != NULL);
}

/** The version of the host this start runs: that of the active set, else the one the caller runs. */
static const char *host_version(const runtime_updates_apply_request *request, const cJSON *set) {
    const char *active = runtime_active_version(set, request->target.host_id);
    return active != NULL ? active : runtime_map_version(running_of(request), request->target.host_id);
}

/** Schedules each fetch in next, leaving out a version a rollback moved away from. */
static int add_fetches(cJSON *next, const cJSON *fetch, const cJSON *rolled_back_from) {
    int added = 1;
    for (const cJSON *target = fetch == NULL ? NULL : fetch->child; added && target != NULL; target = target->next) {
        const char *id = cJSON_GetObjectItemCaseSensitive(target, "id")->valuestring;
        const char *version = cJSON_GetObjectItemCaseSensitive(target, "version")->valuestring;
        const char *rolled_away = runtime_map_version(rolled_back_from, id);
        added = (rolled_away != NULL && strcmp(rolled_away, version) == 0) || runtime_map_set(next, id, version);
    }
    return added;
}

/**
 * The version of a plugin this start runs: the resolved one, unless a rollback moved the plugin away from
 * exactly that version and the one it rolled back to is still installed intact, which then holds.
 */
static const char *plugin_version(const runtime_updates_apply_request *request, const runtime_host_references *recorded,
                                  const char *id, const char *resolved, int *out_of_memory) {
    const char *previous = runtime_map_version(recorded->run, id);
    const char *rolled_away = runtime_map_version(recorded->rolled_back_from, id);
    int holds = rolled_away != NULL && previous != NULL && strcmp(resolved, rolled_away) == 0 &&
                strcmp(previous, rolled_away) != 0 &&
                runtime_bundle_is_sized(request->target.cache, id, previous, out_of_memory);
    return holds ? previous : resolved;
}

/** Sets each plugin's version into run, keeping the version it ran before as its rollback when it changes. */
static int add_plugins(const runtime_updates_apply_request *request, const runtime_host_references *recorded,
                       const cJSON *resolved, start_record *record) {
    int added = record->plugins != NULL;
    for (const cJSON *entry = resolved == NULL ? NULL : resolved->child; added && entry != NULL; entry = entry->next) {
        int out_of_memory = 0;
        const char *version = plugin_version(request, recorded, entry->string, entry->valuestring, &out_of_memory);
        const char *previous = runtime_map_version(recorded->run, entry->string);
        added = !out_of_memory && runtime_map_set(record->plugins, entry->string, version) &&
                runtime_map_set(record->references.run, entry->string, version) &&
                (previous == NULL || strcmp(previous, version) == 0 ||
                 runtime_map_set(record->references.rollback, entry->string, previous));
    }
    return added;
}

/** run is the host's version, then what the caller runs beside it, then its plugins. */
static int complete_run(const runtime_updates_apply_request *request, const runtime_host_references *recorded,
                        const start_plan *plan, start_record *record) {
    int completed = 1;
    const cJSON *running = running_of(request);
    for (const cJSON *entry = running == NULL ? NULL : running->child; completed &&
         entry != NULL; entry = entry->next) {
        completed = !cJSON_IsString(entry) || strcmp(entry->string, request->target.host_id) == 0 ||
                    runtime_map_set(record->references.run, entry->string, entry->valuestring);
    }
    completed = completed &&
                add_plugins(request, recorded, cJSON_GetObjectItemCaseSensitive(plan->plugins, "run"), record) &&
                add_fetches(record->references.next, cJSON_GetObjectItemCaseSensitive(plan->plugins, "fetch"),
                            record->references.rolled_back_from);
    return completed;
}

/** Whether the user pinned plugin id in settings, whose version is then theirs alone and never that of the set. */
static int is_pinned(const cJSON *settings, const char *id) {
    const cJSON *choice = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(settings, "plugins"), id);
    return cJSON_IsString(cJSON_GetObjectItemCaseSensitive(choice, "pin"));
}

/** Adds {message, fix} for what this start could not record, taking problem, which it frees. */
static int note_unrecorded(cJSON *unrecorded, char *problem) {
    cJSON *entry = runtime_updates_unrecorded(problem);
    if (entry == NULL || !cJSON_AddItemToArray(unrecorded, entry)) {
        cJSON_Delete(entry);
        return 0;
    }
    return 1;
}

/** Whether plugin runs now at another version than set holds, by itself and not as the user's pin. */
static int is_moved(const runtime_updates_apply_request *request, const cJSON *set, const cJSON *plugin) {
    const char *active = runtime_active_version(set, plugin->string);
    return set != NULL && !is_pinned(request->settings, plugin->string) &&
           (active == NULL || strcmp(active, plugin->valuestring) != 0);
}

/**
 * Has the active set hold each plugin this start moved by itself, so that every later start runs it too; 0 when memory
 * runs out.
 *
 * @implNote A set that cannot be written is reported in the answer's unrecorded, never refused: a step of a start must
 * not stop the start, and the next one moves the plugin again.
 */
static int activate_moved(const runtime_updates_apply_request *request, const cJSON *set, start_record *record) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, record->plugins) {
        spisor_status status = !is_moved(request, set, plugin)
                                   ? SPISOR_OK
                                   : runtime_activate_bundle(request->target.cache, plugin->string,
                                                             plugin->valuestring);
        const char *parts[3] = {"the record of what is in use could not be written to hold ", plugin->string,
                                " at the version this start runs"};
        if (status == SPISOR_OUT_OF_MEMORY ||
            (status != SPISOR_OK && !note_unrecorded(record->unrecorded, spisor_joined_text(parts, 3)))) {
            return 0;
        }
    }
    return 1;
}

/** Whether set has id in use at version, or not at all, as a program run from outside the cache. */
static int is_in_use(const cJSON *set, const char *id, const char *version) {
    const char *active = runtime_active_version(set, id);
    return active == NULL || strcmp(active, version) == 0;
}

/**
 * Whether set is still the one the start was planned with, and holds what the caller runs already.
 *
 * @implNote An install switches the set only while no run is recorded, which this start does now, so one that began
 * before a switch would go on with hosts of the set before beside plugins of this one.
 */
static int is_as_planned(const runtime_updates_apply_request *request, const cJSON *planned, const cJSON *set) {
    static const char *const switched[] = {"host", "libraries", "hosts", "previous"};
    for (size_t index = 0; index < sizeof switched / sizeof switched[0]; index++) {
        const cJSON *before = cJSON_GetObjectItemCaseSensitive(planned, switched[index]);
        const cJSON *now = cJSON_GetObjectItemCaseSensitive(set, switched[index]);
        if ((before != NULL || now != NULL) && !cJSON_Compare(before, now, 1)) {
            return 0;
        }
    }
    const cJSON *running;
    cJSON_ArrayForEach(running, running_of(request)) {
        if (cJSON_IsString(running) && strcmp(running->string, request->target.host_id) != 0 &&
            !is_in_use(set, running->string, running->valuestring)) {
            return 0;
        }
    }
    return request->version == NULL || is_in_use(set, request->target.host_id, request->version);
}

/** Records what the start runs for the starts after it; 0 with *refusal set, or with it NULL when memory runs out. */
static int record_for_later_starts(const runtime_updates_apply_request *request, const cJSON *set, start_record *record,
                                   cJSON **refusal) {
    char *problem = NULL;
    if (!activate_moved(request, set, record)) {
        return 0;
    }
    if (!runtime_record_host_references(request->target.state, request->target.host_id, &record->references,
                                        &problem)) {
        *refusal = runtime_updates_unrecorded(problem);
        return 0;
    }
    return 1;
}

static int record_start(const runtime_updates_apply_request *request, const start_plan *plan, start_record *record,
                        cJSON **refusal) {
    const runtime_updates_target *host_target = &request->target;
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(host_target->cache, &out_of_memory);
    if (!out_of_memory && !is_as_planned(request, plan->set, set)) {
        cJSON_Delete(set);
        *refusal = runtime_refusal("an update replaced the installed versions while this start began",
                                   "start it again");
        return 0;
    }
    runtime_host_references recorded = runtime_read_host_references(host_target->state, host_target->host_id, refusal);
    const char *version = host_version(request, set);
    int built = !out_of_memory && recorded.run != NULL && start_references(&recorded, record) &&
                (version == NULL || runtime_map_set(record->references.run, host_target->host_id, version)) &&
                complete_run(request, &recorded, plan, record) &&
                (request->action != NULL || record_for_later_starts(request, set, record, refusal));
    runtime_free_host_references(&recorded);
    cJSON_Delete(set);
    return built;
}

static cJSON *started(start_record *record, const char *run_record) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && runtime_add_reference(answer, "plugins", record->plugins) &&
                runtime_add_reference(answer, "run", record->references.run) &&
                runtime_add_reference(answer, "next", record->references.next) &&
                runtime_add_reference(answer, "rollback", record->references.rollback) &&
                runtime_add_reference(answer, "unrecorded", record->unrecorded) &&
                cJSON_AddStringToObject(answer, "runRecord", run_record) != NULL;
    cJSON *copy = built ? cJSON_Duplicate(answer, 1) : NULL;
    cJSON_Delete(answer);
    return copy;
}

static char *unrecorded_run(const runtime_updates_apply_request *request) {
    const char *parts[4] = {"the run record of this start of ", request->target.host_id, " could not be written under ",
                            request->target.state};
    return spisor_joined_text(parts, 4);
}

cJSON *runtime_updates_apply(const runtime_updates_apply_request *request, cJSON **refusal) {
    const runtime_updates_target *host_target = &request->target;
    start_plan plan = {NULL, NULL, NULL};
    *refusal = NULL;
    if (runtime_updates_refuse_platformless(&request->target, refusal)) {
        return NULL;
    }
    if (!plan_start(request, &plan, refusal)) {
        free_plan(&plan);
        return NULL;
    }
    start_record record = {{NULL, NULL, NULL, NULL}, cJSON_CreateObject(), cJSON_CreateArray()};
    spisor_lock *guard = record.unrecorded == NULL ? NULL : runtime_updates_lock_registered(&request->target, refusal);
    int recorded = guard != NULL && record_start(request, &plan, &record, refusal);
    int out_of_memory = 0;
    spisor_prepared_path removal;
    char *run_record = recorded ? runtime_record_action(host_target->state, host_target->host_id, record.references.run,
                                                        request->action, &removal, &out_of_memory)
                                : NULL;
    spisor_unlock(guard);
    cJSON *answer = run_record == NULL ? NULL : started(&record, run_record);
    if (run_record != NULL && answer == NULL) {
        spisor_remove_prepared_file(&removal);
    }
    if (run_record != NULL) {
        spisor_release_prepared_path(&removal);
    }
    if (recorded && run_record == NULL && !out_of_memory) {
        *refusal = runtime_updates_unrecorded(unrecorded_run(request));
    }
    spisor_memory_release(run_record);
    runtime_free_host_references(&record.references);
    cJSON_Delete(record.plugins);
    cJSON_Delete(record.unrecorded);
    free_plan(&plan);
    return answer;
}
