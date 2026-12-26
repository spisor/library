#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "active_set.h"
#include "active_versions.h"
#include "allocation.h"
#include "cache_install.h"
#include "cache_folders.h"
#include "cache_marker.h"
#include "refusal_json.h"
#include "stopping.h"
#include "work_end.h"
#include "cache_sweep.h"
#include "catalog_answer.h"
#include "catalog_time.h"
#include "front_door_choices.h"
#include "host_advice.h"
#include "host_references.h"
#include "install_run.h"
#include "json_service.h"
#include "plugin_choices.h"
#include "catalog.h"
#include "updates_catalog.h"
#include "updates.h"
#include "updates_target.h"
#include "version_map.h"
#include "host_path.h"

#define DEFAULT_INTERVAL_HOURS 24.0
#define NOW_FIX "pass now, the time of the check as toISOString writes it"

/**
 * What one check works from: the sources it asked, the catalog they give, the versions to install, and the versions a
 * rollback moved away from, which it does not schedule.
 */
typedef struct check_plan {
    cJSON *sources;
    cJSON *catalog;
    cJSON *targets;
    cJSON *rolled_back_from;
} check_plan;

/** What one check did, the arrays of its answer. */
typedef struct check_progress {
    cJSON *checked;
    cJSON *fetched;
    cJSON *refused;
} check_progress;

static const cJSON *settings_of(const runtime_updates_check_request *request) {
    return request->settings;
}

/** updates.intervalHours from the ecosystem settings, 24 when it is absent or not a positive number. */
static double interval_hours_of(const cJSON *settings) {
    const cJSON *updates = cJSON_GetObjectItemCaseSensitive(settings, "updates");
    const cJSON *configured = cJSON_IsObject(updates) ? cJSON_GetObjectItemCaseSensitive(updates, "intervalHours") : NULL;
    return cJSON_IsNumber(configured) && isfinite(configured->valuedouble) && configured->valuedouble > 0
               ? configured->valuedouble
               : DEFAULT_INTERVAL_HOURS;
}

static int check_sources(const runtime_updates_check_request *request, const cJSON *sources, const char *now,
                         cJSON *checked, cJSON **refusal) {
    runtime_catalog_check_request asked = {NULL, request->target.cache, now, interval_hours_of(settings_of(request)),
                                           request->stop, request->servers, 0};
    int added = 1;
    for (const cJSON *source = sources->child; added && source != NULL; source = source->next) {
        asked.source = source;
        cJSON *check = runtime_updates_check_source(&asked, refusal);
        added = check != NULL && !runtime_is_stopped(request->stop) && cJSON_AddItemToArray(checked, check);
        if (!added) {
            cJSON_Delete(check);
        }
    }
    return added;
}

/** Adds id@version once; a version held, which a rollback moved away from, is left out. */
static int add_target(cJSON *targets, const char *id, const char *version, const cJSON *held) {
    const char *rolled_away = runtime_map_version(held, id);
    if (rolled_away != NULL && strcmp(rolled_away, version) == 0) {
        return 1;
    }
    for (const cJSON *target = targets->child; target != NULL; target = target->next) {
        if (strcmp(runtime_map_version(target, "id"), id) == 0 &&
            strcmp(runtime_map_version(target, "version"), version) == 0) {
            return 1;
        }
    }
    cJSON *target = cJSON_CreateObject();
    int built = target != NULL && cJSON_AddStringToObject(target, "id", id) != NULL &&
                cJSON_AddStringToObject(target, "version", version) != NULL;
    if (!built || !cJSON_AddItemToArray(targets, target)) {
        cJSON_Delete(target);
        return 0;
    }
    return 1;
}

static int add_targets(cJSON *targets, const cJSON *listed, const cJSON *held) {
    int added = 1;
    for (const cJSON *entry = listed == NULL ? NULL : listed->child; added && entry != NULL; entry = entry->next) {
        const char *id = runtime_map_version(entry, "id");
        const char *version = runtime_map_version(entry, "version");
        added = id == NULL || version == NULL || add_target(targets, id, version, held);
    }
    return added;
}

/** What a version check found on disk, one not read to its end, by its end or as memory ran out, told apart. */
typedef enum disk_state {
    DISK_SOUND,
    DISK_DAMAGED,
    DISK_UNREAD
} disk_state;

/** What check, which it frees, found; NULL is memory running out. */
static disk_state disk_state_of(cJSON *check) {
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(check, "kind"));
    disk_state state = kind == NULL || strcmp(kind, "unread") == 0 ? DISK_UNREAD
                       : strcmp(kind, "damaged") == 0              ? DISK_DAMAGED
                                                                   : DISK_SOUND;
    cJSON_Delete(check);
    return state;
}

/** Whether the installed version has a file whose size or hash differs from the marker; an absent one has not. */
static disk_state damage_on_disk(const char *cache, const char *id, const char *version, const runtime_work_end *end) {
    const char *segments[4] = {cache, "bundles", id, version};
    char *directory = runtime_joined_segments(segments, 4);
    disk_state state = directory == NULL ? DISK_UNREAD
                                         : disk_state_of(runtime_cache_check_version_sizes(directory));
    if (state == DISK_SOUND) {
        state = disk_state_of(runtime_cache_check_version_until(directory, end));
    }
    spisor_memory_release(directory);
    return state;
}

/**
 * Each version run names that is damaged on disk, by size or by hash, to install again.
 *
 * @implNote A start reports no problem of a native host it cannot boot, since nothing of it runs, so the
 * check finds them itself; a marker from before sizes were recorded is repaired this way. A start keeps its
 * size-only check to stay fast, so this hourly scan is what finds damage that kept every size.
 */
static int add_unstartable_targets(cJSON *targets, const char *cache, const cJSON *run, const runtime_work_end *end) {
    int added = 1;
    for (const cJSON *entry = run == NULL ? NULL : run->child; added && entry != NULL; entry = entry->next) {
        disk_state state =
            cJSON_IsString(entry) ? damage_on_disk(cache, entry->string, entry->valuestring, end) : DISK_SOUND;
        added = state != DISK_UNREAD &&
                (state != DISK_DAMAGED || add_target(targets, entry->string, entry->valuestring, NULL));
    }
    return added;
}

/** What the host at version, NULL for one not known, would fetch of the plugins its settings enable. */
static cJSON *plugin_fetches(const runtime_updates_check_request *request, const char *version, const cJSON *catalog,
                             cJSON **refusal) {
    cJSON *settings = runtime_settings_of_loader(settings_of(request), request->target.cache, request->target.host_id,
                                                 version);
    cJSON *resolved = settings == NULL ? NULL
                                       : runtime_updates_resolve_in(catalog, settings, request->defaults,
                                                                    request->target.cache, refusal);
    cJSON *fetch = cJSON_DetachItemFromObjectCaseSensitive(resolved, "fetch");
    cJSON_Delete(resolved);
    cJSON_Delete(settings);
    return fetch;
}

static int is_check_stopped(void *stop) {
    return runtime_is_stopped(stop);
}

static int plan_targets(const runtime_updates_check_request *request, check_plan *plan, cJSON **refusal) {
    runtime_host_references recorded = runtime_read_host_references(request->target.state, request->target.host_id, refusal);
    cJSON *fetch = recorded.run == NULL ? NULL
                                        : plugin_fetches(request, runtime_map_version(recorded.run, request->target.host_id),
                                                         plan->catalog, refusal);
    runtime_work_end end = {is_check_stopped, request->stop};
    plan->targets = cJSON_CreateArray();
    plan->rolled_back_from = recorded.rolled_back_from;
    recorded.rolled_back_from = NULL;
    int planned = recorded.run != NULL && fetch != NULL && plan->targets != NULL &&
                  add_targets(plan->targets, request->problems, NULL) &&
                  add_unstartable_targets(plan->targets, request->target.cache, recorded.run, &end) &&
                  add_targets(plan->targets, fetch, plan->rolled_back_from);
    cJSON_Delete(fetch);
    runtime_free_host_references(&recorded);
    return planned;
}

/**
 * Each target that is not what runs, set into next, leaving out a version a rollback
 * moved away from as the references hold it now, under the lock.
 */
static int schedule(cJSON *next, const cJSON *targets, const runtime_host_references *recorded) {
    int scheduled = 1;
    for (const cJSON *target = targets->child; scheduled && target != NULL; target = target->next) {
        const char *id = runtime_map_version(target, "id");
        const char *version = runtime_map_version(target, "version");
        const char *running = runtime_map_version(recorded->run, id);
        const char *rolled_away = runtime_map_version(recorded->rolled_back_from, id);
        int held = rolled_away != NULL && strcmp(rolled_away, version) == 0;
        if (!held && (running == NULL || strcmp(running, version) != 0)) {
            scheduled = runtime_map_set(next, id, version);
        }
    }
    return scheduled;
}

/** Forgets each version a rollback moved away from once the catalog's latest of that item is another. */
static void release_rollbacks(cJSON *rolled_back_from, const cJSON *catalog) {
    cJSON *entry = rolled_back_from == NULL ? NULL : rolled_back_from->child;
    while (entry != NULL) {
        cJSON *following = entry->next;
        const char *latest = runtime_map_version(runtime_updates_item(catalog, entry->string), "latest");
        if (cJSON_IsString(entry) && latest != NULL && strcmp(latest, entry->valuestring) != 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(rolled_back_from, entry));
        }
        entry = following;
    }
}

/**
 * Adds the targets to next as the references hold them now, under the lock, so no concurrent write is
 * lost, and releases the rollbacks the catalog has moved past.
 */
static int record_next(const runtime_updates_check_request *request, const check_plan *plan, cJSON **refusal) {
    const runtime_updates_target *host_target = &request->target;
    spisor_lock *guard = runtime_updates_lock_registered(&request->target, refusal);
    runtime_host_references recorded =
        guard == NULL ? (runtime_host_references){NULL, NULL, NULL, NULL}
                      : runtime_read_host_references(host_target->state, host_target->host_id, refusal);
    release_rollbacks(recorded.rolled_back_from, plan->catalog);
    int recorded_next = recorded.run != NULL && schedule(recorded.next, plan->targets, &recorded);
    char *problem = NULL;
    if (recorded_next &&
        !runtime_record_host_references(host_target->state, host_target->host_id, &recorded, &problem)) {
        *refusal = runtime_updates_unrecorded(problem);
        recorded_next = 0;
    }
    runtime_free_host_references(&recorded);
    spisor_unlock(guard);
    return recorded_next;
}

static int add_refused(cJSON *refused, const char *name, const char *message, const char *fix) {
    cJSON *entry = cJSON_CreateObject();
    int built = entry != NULL && cJSON_AddStringToObject(entry, "id", name) != NULL &&
                cJSON_AddStringToObject(entry, "message", message) != NULL &&
                cJSON_AddStringToObject(entry, "fix", fix) != NULL;
    if (!built || !cJSON_AddItemToArray(refused, entry)) {
        cJSON_Delete(entry);
        return 0;
    }
    return 1;
}

/** Says that the catalog lists a newer set, which an install switches to as one; 0 when memory runs out. */
static int report_newer_set(const runtime_updates_check_request *request, const check_plan *plan,
                            check_progress *progress) {
    int out_of_memory = 0;
    cJSON *set = runtime_read_active_set(request->target.cache, &out_of_memory);
    const cJSON *item = runtime_item_ahead_of(set, plan->catalog);
    const char *id = item == NULL ? NULL : item->string;
    const char *parts[5] = {"the catalog lists ", id, "@", runtime_map_version(item, "latest"),
                            ", and what belongs together is updated together"};
    char *message = item == NULL ? NULL : spisor_joined_text(parts, 5);
    char *fix = message == NULL ? NULL : runtime_runnable_mend_fix(request->target.cache);
    int reported = !out_of_memory &&
                   (item == NULL || (fix != NULL && add_refused(progress->refused, id, message, fix)));
    spisor_memory_release(fix);
    spisor_memory_release(message);
    cJSON_Delete(set);
    return reported;
}

/**
 * @implNote The install holds no lock: record_next already named the version in next under the lock, so
 * the sweep keeps it while it arrives, and a start or a registration never waits on a download.
 */
static int install_target(const runtime_updates_check_request *request, const check_plan *plan, const char *id,
                          const char *version, const char *name, check_progress *progress) {
    const runtime_updates_target *host_target = &request->target;
    cJSON *refusal = NULL;
    cJSON *answer = runtime_cache_install_version(host_target->cache, id, runtime_updates_item(plan->catalog, id),
                                                  version, host_target->platform, request->stop, request->servers,
                                                  &refusal);
    if (answer == NULL && runtime_is_stopped(request->stop)) {
        cJSON_Delete(refusal);
        return 0;
    }
    int done = answer != NULL ? cJSON_AddItemToArray(progress->fetched, cJSON_CreateString(name))
               : refusal != NULL ? add_refused(progress->refused, name, runtime_map_version(refusal, "message"),
                                               runtime_map_version(refusal, "fix"))
                                 : 0;
    cJSON_Delete(refusal);
    cJSON_Delete(answer);
    return done;
}

static int install_one(const runtime_updates_check_request *request, const check_plan *plan, const cJSON *target,
                       check_progress *progress) {
    const char *id = runtime_map_version(target, "id");
    const char *version = runtime_map_version(target, "version");
    const char *name_parts[3] = {id, "@", version};
    char *name = spisor_joined_text(name_parts, 3);
    int done = name != NULL;
    if (done && runtime_updates_item(plan->catalog, id) == NULL) {
        const char *message_parts[2] = {"no catalog source lists ", id};
        char *message = spisor_joined_text(message_parts, 2);
        done = message != NULL &&
               add_refused(progress->refused, name, message, "add a catalog source that lists it, or disable it");
        spisor_memory_release(message);
    } else if (done) {
        done = install_target(request, plan, id, version, name, progress);
    }
    spisor_memory_release(name);
    return done;
}

static int install_targets(const runtime_updates_check_request *request, const check_plan *plan,
                           check_progress *progress) {
    int installed = 1;
    for (const cJSON *target = plan->targets->child; installed && target != NULL; target = target->next) {
        installed = !runtime_is_stopped(request->stop) && install_one(request, plan, target, progress);
    }
    return installed;
}

/** Sweeps at the check's now with the registry lock held, never through cache.sweep, which takes the lock itself. */
static cJSON *sweep(const runtime_updates_check_request *request, cJSON **refusal) {
    double now = 0;
    if (!runtime_catalog_parse_time(request->now, &now)) {
        const char *parts[1] = {"the call carries a now that is no ISO 8601 time"};
        *refusal = spisor_refusal_json(parts, 1, NOW_FIX);
        return NULL;
    }
    spisor_lock *guard = runtime_updates_lock(&request->target, refusal);
    cJSON *removed =
        guard == NULL ? NULL : runtime_cache_sweep_versions(request->target.cache, request->target.state, now);
    spisor_unlock(guard);
    return removed;
}

static int plan_check(const runtime_updates_check_request *request, const char *now, check_plan *plan,
                      check_progress *progress, cJSON **refusal) {
    plan->sources = runtime_updates_sources(settings_of(request), refusal);
    int checked = plan->sources != NULL && check_sources(request, plan->sources, now, progress->checked, refusal);
    plan->catalog = checked ? runtime_catalog_current(plan->sources, request->target.cache, refusal) : NULL;
    return plan->catalog != NULL && plan_targets(request, plan, refusal);
}

/** Attaches *member to answer, taking it either way; 0 when answer is NULL or memory runs out. */
static int attach_taken(cJSON *answer, const char *name, cJSON **member) {
    cJSON *item = *member;
    *member = NULL;
    return runtime_add_owned(answer, name, item);
}

static cJSON *answer_of(check_progress *progress, cJSON *removed) {
    cJSON *answer = cJSON_CreateObject();
    int built = attach_taken(answer, "checked", &progress->checked);
    built = attach_taken(answer, "fetched", &progress->fetched) && built;
    built = attach_taken(answer, "refused", &progress->refused) && built;
    built = attach_taken(answer, "removed", &removed) && built;
    if (!built) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static void free_check(check_plan *plan, check_progress *progress) {
    cJSON_Delete(plan->sources);
    cJSON_Delete(plan->catalog);
    cJSON_Delete(plan->targets);
    cJSON_Delete(plan->rolled_back_from);
    cJSON_Delete(progress->checked);
    cJSON_Delete(progress->fetched);
    cJSON_Delete(progress->refused);
}

cJSON *runtime_updates_check(const runtime_updates_check_request *request, cJSON **refusal) {
    const char *now = request->now;
    *refusal = NULL;
    if (runtime_updates_refuse_platformless(&request->target, refusal)) {
        return NULL;
    }
    if (now == NULL || now[0] == 0) {
        const char *parts[1] = {"the call carries no now"};
        *refusal = spisor_refusal_json(parts, 1, NOW_FIX);
        return NULL;
    }
    check_plan plan = {NULL, NULL, NULL, NULL};
    check_progress progress = {cJSON_CreateArray(), cJSON_CreateArray(), cJSON_CreateArray()};
    int done = progress.checked != NULL && progress.fetched != NULL && progress.refused != NULL &&
               plan_check(request, now, &plan, &progress, refusal) && record_next(request, &plan, refusal) &&
               install_targets(request, &plan, &progress) && report_newer_set(request, &plan, &progress);
    cJSON *removed = done ? sweep(request, refusal) : NULL;
    cJSON *answer = removed == NULL ? NULL : answer_of(&progress, removed);
    free_check(&plan, &progress);
    return answer;
}
