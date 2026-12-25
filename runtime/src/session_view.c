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
#include "active_versions.h"
#include "cache_refusal.h"
#include "config.h"
#include "host_front_door.h"
#include "host_run_session.h"
#include "front_door_choices.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "process_alive.h"
#include "registry.h"
#include "required_plugins.h"
#include "session_entry.h"
#include "session_list.h"
#include "session_open.h"
#include "session_standing.h"
#include "session_teller.h"
#include "spisor/definition.h"
#include "thread.h"

#define ENABLED_FIX "install it or disable it, then close every window and start again"
#define UNREAD_FIX "close every window and start again"
#define NO_PLUGIN_NAMED "the loader's settings name no plugin any more"
#define NO_LIST "the list of what this session was to run is gone or cannot be read"
#define NOT_INSTALLED_THEN "it was not installed when this session began"
#define DISABLED_SINCE "it was disabled while this session was open"

/**
 * The run's session as its plugins ask about it, under `lock`: `run`, {places, loader, language, own, list, connected?,
 * failed?, active?, frontDoor?, switchedOff} (session_list.h, session_standing.h), or in place of the list `unread` saying why it
 * could not be read. `entryOf` is the front door that asks for the session's secret, absent for none, and `entry` that
 * secret once it was asked for, empty before. `switchedOff` is [id] as the settings said when they could last be read.
 */
static struct {
    spisor_mutex lock;
    cJSON *run;
    char entry[RUNTIME_ENTRY_DIGITS + 1];
} served = {SPISOR_MUTEX_INIT, NULL, ""};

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
    spisor_overwrite(served.entry, sizeof served.entry);
    spisor_mutex_unlock(&served.lock);
    cJSON_Delete(replaced);
}

static int is_among(const cJSON *ids, const char *id) {
    const cJSON *each;
    cJSON_ArrayForEach(each, ids) {
        if (strcmp(each->valuestring, id) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Adds {id: true} of the ids of plugins that are not switched off; 0 when memory runs out. */
static int add_switched_on(cJSON *chosen, const cJSON *plugins, const cJSON *switched_off) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        if (!is_among(switched_off, plugin->string) && cJSON_AddTrueToObject(chosen, plugin->string) == NULL) {
            return 0;
        }
    }
    return 1;
}

/** {id: true} of the plugins of the session that the settings enabled when they could last be read; NULL out of memory. */
static cJSON *last_chosen(const cJSON *run) {
    const cJSON *switched_off = member(run, "switchedOff");
    const cJSON *list = member(run, "list");
    cJSON *chosen = cJSON_CreateObject();
    if (chosen != NULL && (!add_switched_on(chosen, member(list, "planned"), switched_off) ||
                           !add_switched_on(chosen, member(list, "missing"), switched_off))) {
        cJSON_Delete(chosen);
        return NULL;
    }
    return chosen;
}

/** What the loader's settings say now, `chosen` being {id: true} of what they enable, or did when they could be read. */
typedef struct settings_now {
    runtime_loader_layers layers;
    cJSON *chosen;
} settings_now;

/**
 * The loader's settings; NULL with *refusal set when what they say is not sure, or out of memory.
 *
 * @implNote Those of a session name its front door at least, so settings without a plugin lost the file that did.
 */
static cJSON *sure_settings(const cJSON *run, cJSON **refusal) {
    const cJSON *places = member(run, "places");
    cJSON *registration = runtime_usable_registration(runtime_json_text(places, "state"), runtime_json_text(run, "loader"), refusal);
    cJSON *settings = registration == NULL ? NULL
                                           : runtime_sure_ecosystem_settings(runtime_json_text(registration, "home"),
                                                                             runtime_json_text(places, "portable"), refusal);
    cJSON_Delete(registration);
    if (settings != NULL && cJSON_GetArraySize(member(settings, "plugins")) == 0) {
        const char *parts[1] = {NO_PLUGIN_NAMED};
        *refusal = runtime_cache_refusal(parts, 1, UNREAD_FIX);
        cJSON_Delete(settings);
        return NULL;
    }
    return settings;
}

/** 0 when memory runs out. */
static int read_settings(const cJSON *run, settings_now *now) {
    cJSON *unread = NULL;
    memset(now, 0, sizeof *now);
    int is_read = runtime_read_loader_layers(member(run, "places"), runtime_json_text(run, "loader"), &now->layers, &unread);
    if (is_read) {
        cJSON *settings = sure_settings(run, &unread);
        cJSON *own = settings == NULL ? NULL
                                      : runtime_settings_of_standard(settings, now->layers.standard,
                                                                     runtime_json_text(member(run, "places"), "cache"));
        now->chosen = own == NULL ? NULL : runtime_chosen_plugins(own);
        cJSON_Delete(own);
        cJSON_Delete(settings);
    }
    if (now->chosen == NULL && unread != NULL) {
        now->chosen = last_chosen(run);
    }
    cJSON_Delete(unread);
    return now->chosen != NULL;
}

static void free_settings(settings_now *now) {
    cJSON_Delete(now->chosen);
    runtime_free_loader_layers(&now->layers);
}

static cJSON *missing_refusal(const char *id) {
    const char *parts[2] = {id, " is enabled and not installed"};
    return runtime_cache_refusal(parts, 2, ENABLED_FIX);
}

/**
 * Adds to meant one that was enabled and not installed as the session began; 0 with *refusal set while nobody can tell
 * what it provides, or out of memory. One that is disabled by now and was never installed is no part of it.
 */
static int add_missing(cJSON *meant, const char *cache, const char *id, const settings_now *now, const cJSON *installed,
                       cJSON **refusal) {
    int is_chosen = member(now->chosen, id) != NULL;
    int out_of_memory = 0;
    cJSON *entry = runtime_describe_installed(cache, installed, id, &out_of_memory);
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
    cJSON *installed = runtime_active_versions(cache, now->layers.settings, now->layers.catalog);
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

/** Adds the ids of plugins, an object by id, that settings do not enable, each once; 0 when memory runs out. */
static int add_disabled(cJSON *ids, const cJSON *plugins, const cJSON *settings) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        if (runtime_plugin_enabled(settings, plugin->string) || is_among(ids, plugin->string)) {
            continue;
        }
        cJSON *id = cJSON_CreateString(plugin->string);
        if (id == NULL || !cJSON_AddItemToArray(ids, id)) {
            cJSON_Delete(id);
            return 0;
        }
    }
    return 1;
}

/** [id] of the plugins that settings name, or the session has, and that settings do not enable; NULL when memory runs out. */
static cJSON *disabled_in(const cJSON *settings, const cJSON *list) {
    cJSON *ids = cJSON_CreateArray();
    const cJSON *named = member(settings, "plugins");
    if (ids != NULL && (!add_disabled(ids, cJSON_IsObject(named) ? named : NULL, settings) ||
                        !add_disabled(ids, member(list, "planned"), settings) ||
                        !add_disabled(ids, member(list, "missing"), settings))) {
        cJSON_Delete(ids);
        return NULL;
    }
    return ids;
}

/**
 * {ids, unread?} of run, what the settings say now noted in it; NULL when memory runs out.
 *
 * @implNote Settings that cannot be read, as while an editor writes them, switch nothing on or off: what they last said
 * holds, and whoever asks is told so.
 */
static cJSON *note_switched_off(cJSON *run) {
    cJSON *refusal = NULL;
    cJSON *settings = sure_settings(run, &refusal);
    cJSON *ids = settings == NULL ? NULL : disabled_in(settings, member(run, "list"));
    const char *unread = runtime_json_text(refusal, "message");
    cJSON *told = ids == NULL && unread == NULL ? NULL : cJSON_CreateObject();
    int built = told != NULL && (unread == NULL || cJSON_AddStringToObject(told, "unread", unread) != NULL);
    cJSON_Delete(settings);
    cJSON_Delete(refusal);
    if (ids != NULL) {
        cJSON_DeleteItemFromObjectCaseSensitive(run, "switchedOff");
        built = runtime_add_owned(run, "switchedOff", ids) && built;
    }
    if (!built || !add_copy(told, "ids", member(run, "switchedOff"))) {
        cJSON_Delete(told);
        return NULL;
    }
    return told;
}

/** @implNote Read under the lock, so of two that ask at once none notes what the settings said before the other. */
static cJSON *tell_switched_off(cJSON **refusal) {
    (void)refusal;
    spisor_mutex_lock(&served.lock);
    cJSON *told = served.run == NULL ? NULL : note_switched_off(served.run);
    spisor_mutex_unlock(&served.lock);
    return told;
}

static cJSON *not_front_door_refusal(void) {
    return runtime_refusal("only the loader's front door is told what lets the session's windows in, and only when its manifest "
                           "asks for it",
                           "declare frontDoor.entry as path in the front door's manifest");
}

/**
 * The secret of the session run serves, freed with runtime_free_entry: drawn when there is none, else as it stands now, since
 * a front door may outlive the session it began in; NULL with *refusal set, or out of memory.
 *
 * @implNote One that is gone or cannot be read is never drawn again while this run knows it: the windows still have it.
 */
static char *entry_of(const cJSON *run, char *known, cJSON **refusal) {
    const char *state = runtime_json_text(member(run, "places"), "state");
    const char *loader = runtime_json_text(run, "loader");
    int out_of_memory = 0;
    if (known[0] == '\0' && !runtime_make_entry(state, loader, refusal)) {
        return NULL;
    }
    char *secret = runtime_read_entry(state, loader, &out_of_memory);
    if (secret == NULL && !out_of_memory) {
        secret = known[0] == '\0' ? NULL : spisor_memory_duplicate_text(known);
    }
    if (secret != NULL) {
        snprintf(known, RUNTIME_ENTRY_DIGITS + 1, "%s", secret);
    }
    return secret;
}

/** {secret, earlier: [secret]}, or NULL when memory runs out. */
static cJSON *told_entries(const char *secret, const runtime_earlier_entries *earlier) {
    cJSON *told = cJSON_CreateObject();
    cJSON *before = told == NULL || cJSON_AddStringToObject(told, "secret", secret) == NULL
                        ? NULL
                        : cJSON_AddArrayToObject(told, "earlier");
    int is_whole = before != NULL;
    for (size_t index = 0; is_whole && index < earlier->count; index++) {
        is_whole = cJSON_AddItemToArray(before, cJSON_CreateString(earlier->secrets[index]));
    }
    if (!is_whole) {
        cJSON_Delete(told);
        return NULL;
    }
    return told;
}

static cJSON *tell_entry(const char *plugin, cJSON **refusal) {
    spisor_mutex_lock(&served.lock);
    const char *front_door = runtime_json_text(served.run, "entryOf");
    int is_asked_by_it = front_door != NULL && strcmp(front_door, plugin) == 0;
    char *secret = is_asked_by_it ? entry_of(served.run, served.entry, refusal) : NULL;
    runtime_earlier_entries earlier = {{{0}}, 0};
    int is_read = secret != NULL && runtime_read_earlier_entries(runtime_json_text(member(served.run, "places"), "state"),
                                                                 runtime_json_text(served.run, "loader"), &earlier);
    spisor_mutex_unlock(&served.lock);
    cJSON *told = is_read ? told_entries(secret, &earlier) : NULL;
    runtime_free_entry(secret);
    if (!is_asked_by_it) {
        *refusal = not_front_door_refusal();
    }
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
 * @implNote A run beside no open window begins a session of its own and soon ends, so only one beside a window without a
 * list lost it. One inside its application is held by nobody as well, and there the process is the window: a host it loads
 * again goes on with the list the one before it kept under the process.
 */
static cJSON *list_of(const runtime_host_run *run, int *is_kept, cJSON **refusal) {
    const cJSON *places = member(run->started, "places");
    const char *state = runtime_json_text(places, "state");
    int out_of_memory = 0;
    char *inside = run->in_process ? name_inside(run) : NULL;
    cJSON *list = inside == NULL ? NULL : runtime_session_list(state, inside, &out_of_memory);
    spisor_memory_release(inside);
    if (list != NULL || out_of_memory) {
        return list;
    }
    runtime_session_place place = {state, run->host_id, NULL, NULL};
    runtime_session_openness openness = runtime_look_for_windows(&place, 0);
    if (openness == RUNTIME_SESSION_OPENNESS_OUT_OF_MEMORY) {
        return NULL;
    }
    *is_kept = openness != RUNTIME_SESSION_CLOSED;
    if (!*is_kept) {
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

static int add_entry_of(cJSON *served_run, const runtime_host_run *run) {
    int asks = 0;
    return runtime_front_door_asks_entry(run, &asks) &&
           (!asks || cJSON_AddStringToObject(served_run, "entryOf", runtime_front_door_of(run)) != NULL);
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
    int built = served_run != NULL && cJSON_AddArrayToObject(served_run, "switchedOff") != NULL && add_copy(served_run, "places", member(run->started, "places")) &&
                cJSON_AddStringToObject(served_run, "loader", run->host_id) != NULL &&
                cJSON_AddStringToObject(served_run, "language", language) != NULL &&
                add_copy(served_run, "connected", runtime_run_session(run)) && add_own(served_run, run) &&
                add_list(served_run, run) && add_front_door(served_run, run) && add_entry_of(served_run, run);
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
    cJSON *at_first = note_switched_off(served_run);
    if (at_first == NULL) {
        cJSON_Delete(served_run);
        return 0;
    }
    cJSON_Delete(at_first);
    replace_run(served_run);
    runtime_session_told_by(tell, tell_switched_off, tell_entry);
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
    runtime_session_told_by(NULL, NULL, NULL);
    replace_run(NULL);
}
