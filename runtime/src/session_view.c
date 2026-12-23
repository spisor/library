#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_view.h"

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

#include "allocation.h"
#include "cache_installed.h"
#include "cache_refusal.h"
#include "host_run_session.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "process_alive.h"
#include "session_layers.h"
#include "session_list.h"
#include "session_standing.h"
#include "session_teller.h"
#include "thread.h"

#define ENABLED_FIX "install it or disable it, then close every window and start again"
#define UNREAD_FIX "close every window and start again"
#define NO_LIST "the list of what this session was to run is gone or cannot be read"
#define NOT_INSTALLED_THEN "it was not installed when this session began"
#define DISABLED_SINCE "it was disabled while this session was open"

/**
 * The run's session as its plugins ask about it, under `lock`: `run`, {places, loader, language, own, list, connected?,
 * failed?, active?, frontDoor?} (session_list.h, session_standing.h), or in place of the list `unread` saying why it
 * could not be read.
 */
static struct {
    spisor_mutex lock;
    cJSON *run;
} served = {SPISOR_MUTEX_INIT, NULL};

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Adds a copy of item, nothing for NULL; 0 when memory runs out. */
static int add_copy(cJSON *object, const char *name, const cJSON *item) {
    return item == NULL || runtime_add_owned(object, name, cJSON_Duplicate(item, 1));
}

static void replace_run(cJSON *run) {
    spisor_mutex_lock(&served.lock);
    cJSON *replaced = served.run;
    served.run = run;
    spisor_mutex_unlock(&served.lock);
    cJSON_Delete(replaced);
}

/** What the loader's settings say now: `chosen`, {id: true} of what they enable, both NULL when they cannot be read. */
typedef struct settings_now {
    runtime_loader_layers layers;
    cJSON *chosen;
} settings_now;

/** 0 when memory runs out. */
static int read_settings(const cJSON *run, settings_now *now) {
    cJSON *unread = NULL;
    memset(now, 0, sizeof *now);
    int is_read = runtime_read_loader_layers(member(run, "places"), runtime_json_text(run, "loader"), &now->layers, &unread);
    int is_refused = unread != NULL;
    cJSON_Delete(unread);
    now->chosen = is_read ? runtime_chosen_plugins(now->layers.settings) : NULL;
    return is_read ? now->chosen != NULL : is_refused;
}

static void free_settings(settings_now *now) {
    cJSON_Delete(now->chosen);
    runtime_free_loader_layers(&now->layers);
}

static cJSON *missing_refusal(const char *id) {
    const char *parts[2] = {id, " is enabled and not installed"};
    return runtime_cache_refusal(parts, 2, ENABLED_FIX);
}

/** What the plugin id provides as it is installed in version, NULL for NULL or for one without a manifest, or out of memory. */
static cJSON *described_alone(const char *cache, const char *id, const cJSON *version, int *out_of_memory) {
    cJSON *run = cJSON_CreateObject();
    cJSON *described = add_copy(run, id, version) ? runtime_session_describe(cache, run, NULL) : NULL;
    cJSON *entry = cJSON_DetachItemFromObjectCaseSensitive(described, id);
    *out_of_memory = described == NULL;
    cJSON_Delete(described);
    cJSON_Delete(run);
    return entry;
}

/**
 * Adds to meant one that was enabled and not installed as the session began; 0 with *refusal set while nobody can tell
 * what it provides, or out of memory. One that is disabled by now and was never installed is no part of it.
 */
static int add_missing(cJSON *meant, const char *cache, const char *id, const settings_now *now, const cJSON *installed,
                       cJSON **refusal) {
    const cJSON *versions = member(installed, id);
    const cJSON *version = versions == NULL ? NULL : cJSON_GetArrayItem(versions, cJSON_GetArraySize(versions) - 1);
    int is_chosen = now->chosen == NULL || member(now->chosen, id) != NULL;
    int out_of_memory = 0;
    cJSON *entry = described_alone(cache, id, version, &out_of_memory);
    if (entry == NULL) {
        *refusal = is_chosen && !out_of_memory ? missing_refusal(id) : NULL;
        return !is_chosen && !out_of_memory;
    }
    int added = cJSON_AddStringToObject(entry, "absent", is_chosen ? NOT_INSTALLED_THEN : DISABLED_SINCE) != NULL &&
                add_copy(meant, id, entry);
    cJSON_Delete(entry);
    return added;
}

/** What the session was to run, its missing plugins as they stand now; NULL as add_missing. */
static cJSON *meant_to_run(const cJSON *run, const settings_now *now, cJSON **refusal) {
    const char *cache = runtime_json_text(member(run, "places"), "cache");
    const cJSON *list = member(run, "list");
    cJSON *meant = cJSON_Duplicate(member(list, "planned"), 1);
    cJSON *installed = runtime_cache_installed_bundles(cache);
    int built = meant != NULL && installed != NULL;
    const cJSON *id;
    cJSON_ArrayForEach(id, member(list, "missing")) {
        built = built && add_missing(meant, cache, id->string, now, installed, refusal);
    }
    cJSON_Delete(installed);
    if (!built) {
        cJSON_Delete(meant);
        return NULL;
    }
    return meant;
}

static cJSON *tell_of(const cJSON *run, const char *service, cJSON **refusal) {
    const char *unread = runtime_json_text(run, "unread");
    if (unread != NULL) {
        *refusal = runtime_cache_refusal(&unread, 1, UNREAD_FIX);
        return NULL;
    }
    settings_now now;
    const cJSON *places = member(run, "places");
    cJSON *meant = read_settings(run, &now) ? meant_to_run(run, &now, refusal) : NULL;
    cJSON *told = NULL;
    if (meant != NULL) {
        runtime_session_view view = {runtime_json_text(places, "state"),
                                     runtime_json_text(places, "cache"),
                                     runtime_json_text(run, "loader"),
                                     runtime_json_text(run, "language"),
                                     runtime_json_text(run, "frontDoor"),
                                     meant,
                                     member(run, "own"),
                                     member(run, "connected"),
                                     cJSON_IsTrue(member(run, "active")),
                                     member(run, "failed"),
                                     now.chosen};
        told = runtime_session_standing(&view, now.layers.plugins, service, refusal);
    }
    cJSON_Delete(meant);
    free_settings(&now);
    return told;
}

/** @implNote Told from a copy, so a question that reads files never holds up the run's own next step. */
static cJSON *tell(const char *service, cJSON **refusal) {
    spisor_mutex_lock(&served.lock);
    cJSON *run = served.run == NULL ? NULL : cJSON_Duplicate(served.run, 1);
    spisor_mutex_unlock(&served.lock);
    cJSON *told = run == NULL ? NULL : tell_of(run, service, refusal);
    cJSON_Delete(run);
    return told;
}

/** Under what the list of a session is kept whose front door runs inside this process, freed; NULL when memory runs out. */
static char *name_inside(const runtime_host_run *run) {
    double pid = (double)current_process_id();
    char process[64];
    snprintf(process, sizeof process, ".%.0f-%.0f", pid, runtime_process_start(pid));
    const char *parts[2] = {run->host_id, process};
    return runtime_cache_text(parts, 2);
}

/**
 * The list of the session run serves, whether or not it is kept by whoever holds the session; NULL with *refusal set when
 * it cannot be read, or with it NULL when memory runs out.
 *
 * @implNote A run nobody holds begins a session of its own and soon ends, so only a held one without a list lost it. One
 * inside its application is held by nobody as well, and there the process is the window: a host it loads again goes on
 * with the list the one before it kept under the process.
 */
static cJSON *list_of(const runtime_host_run *run, int *is_kept, cJSON **refusal) {
    const cJSON *places = member(run->started, "places");
    const char *state = runtime_json_text(places, "state");
    int out_of_memory = 0;
    char *inside = run->in_process ? name_inside(run) : NULL;
    cJSON *list = inside == NULL ? NULL : runtime_session_list(state, inside, &out_of_memory);
    spisor_memory_release(inside);
    int held = list != NULL || out_of_memory ? 0 : runtime_is_held_by_others(state, run->run_id, 0);
    *is_kept = held == 1;
    if (list != NULL || out_of_memory || held < 0) {
        return list;
    }
    if (!held) {
        return runtime_new_session_list(places, run->host_id, refusal);
    }
    list = runtime_session_list(state, run->host_id, &out_of_memory);
    if (list == NULL && !out_of_memory) {
        const char *parts[1] = {NO_LIST};
        *refusal = runtime_cache_refusal(parts, 1, UNREAD_FIX);
    }
    return list;
}

/** Keeps list under this process, whose application the run serves from inside. */
static int keep_inside(const runtime_host_run *run, const cJSON *list, cJSON **refusal) {
    const char *state = runtime_json_text(member(run->started, "places"), "state");
    char *name = name_inside(run);
    runtime_forget_ended_lists(state, run->host_id);
    int kept = name != NULL && runtime_write_session_list(state, name, list, refusal);
    spisor_memory_release(name);
    return kept;
}

/** Has list name whatever run was planned with too, and keeps it where the session's next run finds it. */
static int keep_list(const runtime_host_run *run, cJSON *list, int is_kept, cJSON **refusal) {
    const cJSON *places = member(run->started, "places");
    int is_longer = 0;
    int extended = runtime_extend_session_list(list, runtime_json_text(places, "cache"),
                                               member(member(run->started, "plan"), "run"), &is_longer);
    return !extended          ? 0
           : run->in_process ? keep_inside(run, list, refusal)
                             : !is_kept || !is_longer ||
                                   runtime_write_session_list(runtime_json_text(places, "state"), run->host_id, list, refusal);
}

/** Adds the session's list, or why there is none; 0 when memory runs out. */
static int add_list(cJSON *served_run, const runtime_host_run *run) {
    cJSON *refusal = NULL;
    int is_kept = 0;
    cJSON *list = list_of(run, &is_kept, &refusal);
    int is_told = list != NULL && keep_list(run, list, is_kept, &refusal);
    const char *why = runtime_json_text(refusal, "message");
    int added = is_told ? add_copy(served_run, "list", list)
                        : why != NULL && cJSON_AddStringToObject(served_run, "unread", why) != NULL;
    cJSON_Delete(refusal);
    cJSON_Delete(list);
    return added;
}

/** Adds the front door's language, NULL for a loader whose plugins have none, or why it cannot be read. */
static int add_front_door(cJSON *served_run, const runtime_host_run *run) {
    runtime_loader_layers layers;
    cJSON *refusal = NULL;
    memset(&layers, 0, sizeof layers);
    int is_read = runtime_read_loader_layers(member(run->started, "places"), run->host_id, &layers, &refusal) &&
                  runtime_read_front_door(&layers, &refusal);
    const char *why = runtime_json_text(refusal, "message");
    int added = is_read ? layers.front_door == NULL ||
                              cJSON_AddStringToObject(served_run, "frontDoor", layers.front_door) != NULL
                        : why != NULL && (member(served_run, "unread") != NULL ||
                                          cJSON_AddStringToObject(served_run, "unread", why) != NULL);
    cJSON_Delete(refusal);
    runtime_free_loader_layers(&layers);
    return added;
}

static int add_own(cJSON *served_run, const runtime_host_run *run) {
    cJSON *own = cJSON_AddObjectToObject(served_run, "own");
    const cJSON *plugin;
    int added = own != NULL;
    cJSON_ArrayForEach(plugin, member(run->located, "located")) {
        added = added && cJSON_AddTrueToObject(own, runtime_json_text(plugin, "id")) != NULL;
    }
    return added;
}

/** The members of served.run a run has from its start on; NULL when memory runs out. */
static cJSON *described(const runtime_host_run *run, const char *language) {
    cJSON *served_run = cJSON_CreateObject();
    int built = served_run != NULL && add_copy(served_run, "places", member(run->started, "places")) &&
                cJSON_AddStringToObject(served_run, "loader", run->host_id) != NULL &&
                cJSON_AddStringToObject(served_run, "language", language) != NULL &&
                add_copy(served_run, "connected", runtime_run_session(run)) && add_own(served_run, run) &&
                add_list(served_run, run) && add_front_door(served_run, run);
    if (!built) {
        cJSON_Delete(served_run);
        return NULL;
    }
    return served_run;
}

int runtime_session_view_open(const runtime_host_run *run, const char *language) {
    if (run->mode != WEIVEL_STANDARD_HOST_SERVE) {
        return 1;
    }
    cJSON *served_run = described(run, language);
    if (served_run == NULL) {
        return 0;
    }
    replace_run(served_run);
    runtime_session_told_by(tell);
    return 1;
}

/** {id: why} of the plugins that were not activated; NULL when memory runs out. */
static cJSON *failed_of(const runtime_host_run *run, const weivel_standard_host_outcome *outcomes, size_t count) {
    cJSON *failed = cJSON_CreateObject();
    const cJSON *plugin;
    size_t index = 0;
    cJSON_ArrayForEach(plugin, member(run->located, "located")) {
        const weivel_standard_host_outcome *outcome = index < count ? &outcomes[index] : NULL;
        const char *why = outcome == NULL || outcome->detail == NULL || outcome->detail[0] == '\0' ? "it did not start"
                                                                                                     : outcome->detail;
        index++;
        if (failed != NULL && outcome != NULL && outcome->state != WEIVEL_STANDARD_HOST_ACTIVATED &&
            cJSON_AddStringToObject(failed, runtime_json_text(plugin, "id"), why) == NULL) {
            cJSON_Delete(failed);
            failed = NULL;
        }
    }
    return failed;
}

int runtime_session_view_activated(const runtime_host_run *run, const weivel_standard_host_outcome *outcomes, size_t count) {
    cJSON *failed = failed_of(run, outcomes, count);
    int noted = failed != NULL;
    spisor_mutex_lock(&served.lock);
    if (served.run != NULL && noted) {
        cJSON_DeleteItemFromObjectCaseSensitive(served.run, "connected");
        noted = add_copy(served.run, "connected", runtime_run_session(run)) && add_copy(served.run, "failed", failed) &&
                cJSON_AddTrueToObject(served.run, "active") != NULL;
    }
    spisor_mutex_unlock(&served.lock);
    cJSON_Delete(failed);
    return noted;
}

void runtime_session_view_close(void) {
    runtime_session_told_by(NULL);
    replace_run(NULL);
}
