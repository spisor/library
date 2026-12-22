#include "hosts_start.h"
#include "allocation.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_locate.h"
#include "cache_folders.h"
#include "cache_refusal.h"
#include "catalog.h"
#include "catalog_answer.h"
#include "catalog_patterns.h"
#include "config.h"
#include "file_times.h"
#include "host_references.h"
#include "hosts_crossings.h"
#include "json_service.h"
#include "node_json_file.h"
#include "paths.h"
#include "places.h"
#include "platform_key.h"
#include "processes_ready.h"
#include "registry.h"
#include "required_plugins.h"
#include "run_records.h"
#include "session_wire.h"
#include "text_copy.h"
#include "cJSON.h"
#include "updates.h"
#include "updates_catalog.h"
#include "user_home.h"
#include "version_map.h"
#include "json_members.h"
#include "definition_support.h"

#define WRITABLE_STATE_FIX "check that SPISOR_STATE names a writable folder, then try again"

/**
 * What a start resolved before it plans: its places, its identity, its settings and what it runs beside its plugins;
 * and once planned, the identity its run publishes and holds under, the loader's standard it read, NULL for none, and the
 * language of its front door, NULL for none.
 */
typedef struct start_context {
    runtime_hosts_start_request argument;
    cJSON *places;
    const char *state;
    const char *cache;
    const char *portable;
    cJSON *identity;
    cJSON *settings;
    cJSON *running;
    char *run_id;
    cJSON *standard;
    char *front_door;
} start_context;

static cJSON *request_refusal(const char *member, const char *shape) {
    char message[256];
    char fix[512];
    snprintf(message, sizeof message, "the call carries no usable %s", member);
    snprintf(fix, sizeof fix, "pass %s as %s", member, shape);
    return runtime_refusal(message, fix);
}

static int is_usable_request(const runtime_hosts_start_request *start, cJSON **refusal) {
    if (!runtime_is_version_map(start->environment)) {
        *refusal = request_refusal("environment", "an object of variable names to string values");
    } else if (!runtime_is_text(start->host_id) || !runtime_is_plain_host_id(start->host_id)) {
        *refusal = request_refusal("hostId", "the id of the host to start, a plain file name");
    } else if (!runtime_is_text(start->layer_id) || !runtime_is_text(start->layer_version)) {
        *refusal = request_refusal("layer", "the layer bundle's id and its version");
    } else if (!runtime_is_version_map(start->libraries)) {
        *refusal = request_refusal("libraries", "an object of the loaded library ids to their versions");
    } else if (!runtime_catalog_is_language(start->layer_language)) {
        *refusal = request_refusal("layerLanguage", "a language name, as a catalog's plugin item names its language");
    }
    return *refusal == NULL;
}

static cJSON *identity_of(const cJSON *registration) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(registration, "application");
    cJSON *identity = cJSON_CreateObject();
    int built = identity != NULL &&
                cJSON_AddStringToObject(identity, "version", runtime_json_text(registration, "version")) != NULL &&
                cJSON_AddStringToObject(identity, "home", runtime_json_text(registration, "home")) != NULL &&
                cJSON_AddBoolToObject(identity, "requiresCommand",
                                      cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(registration, "requiresCommand"))) != NULL &&
                (!cJSON_IsObject(application) ||
                 runtime_add_owned(identity, "application", cJSON_Duplicate(application, 1)));
    if (!built) {
        cJSON_Delete(identity);
        return NULL;
    }
    return identity;
}

static cJSON *settings_of(const char *home, const char *portable, cJSON **refusal) {
    if (!runtime_is_usable_home(home)) {
        *refusal = runtime_refusal(RUNTIME_UNUSABLE_HOME_MESSAGE, RUNTIME_UNUSABLE_HOME_FIX);
        return NULL;
    }
    int failed = 0;
    return runtime_read_ecosystem_settings(home, NULL, portable, &failed);
}

/** The host at the version it is registered at, the layer and every library: what the start runs beside its plugins. */
static cJSON *running_of(const runtime_hosts_start_request *start, const char *host_version) {
    cJSON *running = cJSON_CreateObject();
    int built = running != NULL && runtime_map_set(running, start->host_id, host_version) &&
                runtime_map_set(running, start->layer_id, start->layer_version) &&
                runtime_map_merge(running, start->libraries);
    if (!built) {
        cJSON_Delete(running);
        return NULL;
    }
    return running;
}

static int prepare(start_context *context, cJSON **refusal) {
    context->places = runtime_places_of_environment(context->argument.environment, refusal);
    context->state = runtime_json_nonempty_text(context->places, "state");
    context->cache = runtime_json_nonempty_text(context->places, "cache");
    context->portable = runtime_json_nonempty_text(context->places, "portable");
    cJSON *registration =
        context->places == NULL ? NULL : runtime_usable_registration(context->state, context->argument.host_id, refusal);
    context->identity = registration == NULL ? NULL : identity_of(registration);
    cJSON_Delete(registration);
    context->settings = context->identity == NULL
                            ? NULL
                            : settings_of(runtime_json_text(context->identity, "home"), context->portable, refusal);
    context->running = context->settings == NULL
                           ? NULL
                           : running_of(&context->argument, runtime_json_text(context->identity, "version"));
    return context->running != NULL;
}

/** Whether the start is the SERVE session start of the layer holding the front door, the one start that applies. */
static int is_front_door_session(const start_context *context) {
    return context->argument.session && !context->argument.in_process &&
           strcmp(context->run_id, context->argument.host_id) == 0;
}

static runtime_updates_target updates_target(const start_context *context) {
    runtime_updates_target target = {context->state, context->cache, context->argument.host_id, runtime_platform_key()};
    return target;
}

static cJSON *applied(const start_context *context, cJSON **refusal) {
    runtime_updates_apply_request request = {updates_target(context), context->settings, NULL, context->running, NULL};
    return runtime_updates_apply(&request, refusal);
}

/** 1 when a live run record of any process names host_id, 0 when none does, -1 when memory runs out. */
static int runs_live(const char *state, const char *host_id) {
    cJSON *runs = runtime_live_runs(state, runtime_now_milliseconds());
    if (runs == NULL) {
        return -1;
    }
    int live = 0;
    for (const cJSON *run = runs->child; !live && run != NULL; run = run->next) {
        live = cJSON_GetObjectItemCaseSensitive(run, host_id) != NULL;
    }
    cJSON_Delete(runs);
    return live;
}

static cJSON *unwritable_run_record(const char *host_id) {
    char message[512];
    snprintf(message, sizeof message, "the run record of %s could not be written", host_id);
    return runtime_refusal(message, WRITABLE_STATE_FIX);
}

/**
 * run with every id of running it does not name added, so the run record of a layer reusing another layer's run
 * also names the layer item and libraries it runs on.
 */
static cJSON *run_beside(const cJSON *run, const cJSON *running) {
    cJSON *merged = cJSON_Duplicate(run, 1);
    for (const cJSON *entry = running->child; merged != NULL && entry != NULL; entry = entry->next) {
        if (cJSON_GetObjectItemCaseSensitive(merged, entry->string) == NULL &&
            !runtime_map_set(merged, entry->string, entry->valuestring)) {
            cJSON_Delete(merged);
            merged = NULL;
        }
    }
    return merged;
}

static cJSON *plugins_beside(const cJSON *run, const cJSON *running) {
    cJSON *plugins = cJSON_CreateObject();
    for (const cJSON *entry = run->child; plugins != NULL && entry != NULL; entry = entry->next) {
        if (cJSON_GetObjectItemCaseSensitive(running, entry->string) == NULL && !runtime_map_set(plugins, entry->string, entry->valuestring)) {
            cJSON_Delete(plugins);
            plugins = NULL;
        }
    }
    return plugins;
}

static cJSON *reused_plan(const start_context *context, const cJSON *recorded, cJSON **refusal) {
    int out_of_memory = 0;
    spisor_prepared_path removal;
    cJSON *run = run_beside(recorded, context->running);
    char *record = run == NULL ? NULL
                               : runtime_record_run(context->state, context->argument.host_id, run,
                                                    RUNTIME_DEFAULT_CHECK_MILLISECONDS, &removal, &out_of_memory);
    if (record == NULL) {
        *refusal = out_of_memory || run == NULL ? NULL : unwritable_run_record(context->argument.host_id);
        cJSON_Delete(run);
        return NULL;
    }
    cJSON *plan = cJSON_CreateObject();
    if (plan == NULL) {
        cJSON_Delete(run);
    }
    int built = plan != NULL && runtime_add_owned(plan, "run", run) &&
                runtime_add_owned(plan, "plugins", plugins_beside(recorded, context->running)) &&
                runtime_add_owned(plan, "unrecorded", cJSON_CreateArray()) &&
                cJSON_AddStringToObject(plan, "runRecord", record) != NULL;
    if (!built) {
        spisor_remove_prepared_file(&removal);
        cJSON_Delete(plan);
        plan = NULL;
    }
    spisor_release_prepared_path(&removal);
    spisor_memory_release(record);
    return plan;
}

/**
 * What a start that is not the front door's session start runs, an in-process one and another layer's session start
 * included: the run the host's last start recorded, while a live run record names the host, else what updates.apply
 * answers.
 *
 * @implNote updates.apply may switch the host and its plugins to a scheduled version and rewrite their
 * references, which a second process beside a running session host must not do; a host with no live run
 * has no running session to switch under, so it is applied, which is also what starts a plugin enabled
 * since the last start. The check and the apply are not one step, and need not be: updates.apply holds
 * the registry lock from reading the references to writing them, so a session starting in between applies
 * first, and this apply finds the scheduled version consumed and switches nothing (updates_test,
 * it_converges_two_starts_of_one_host_that_race_on_its_scheduled_version).
 */
static cJSON *recorded_or_applied(const start_context *context, int *reused, cJSON **refusal) {
    runtime_updates_target target = updates_target(context);
    cJSON *recorded = runtime_updates_recorded(&target, refusal);
    const cJSON *run = cJSON_GetObjectItemCaseSensitive(recorded, "run");
    int live = run == NULL || run->child == NULL ? 0 : runs_live(context->state, context->argument.host_id);
    cJSON *plan = NULL;
    if (recorded != NULL && live == 1) {
        *reused = 1;
        plan = reused_plan(context, run, refusal);
    } else if (recorded != NULL && live == 0) {
        plan = applied(context, refusal);
    }
    cJSON_Delete(recorded);
    return plan;
}

/**
 * The plan of the start: what updates.apply answers for the session start of the layer holding the front door, else
 * what recorded_or_applied answers.
 *
 * @implNote One apply per session: a second layer applying beside the first would record a run of its own layer alone
 * and an empty rollback over the first's, so launch starts the front door's layer first and the other reuses its run.
 */
static cJSON *planned(const start_context *context, int *reused, cJSON **refusal) {
    *reused = 0;
    return is_front_door_session(context) ? applied(context, refusal) : recorded_or_applied(context, reused, refusal);
}

/**
 * Whether every plugin the loader's standard requires is installed and enabled, for a session start, SERVE or
 * in-process; 1 for any other start, an action's among them; 0 with *refusal set as runtime_check_required_plugins says.
 *
 * @implNote launch runs the same check before it starts any layer, to fail fast; this is the one gate every session
 * start passes, an in-process start having no launch before it.
 */
static int has_required_plugins(const start_context *context, const runtime_loader_layers *layers, cJSON **refusal) {
    return !context->argument.session || context->argument.action_plugin != NULL ||
           runtime_check_required_plugins(context->cache, context->portable, context->argument.host_id,
                                          runtime_json_nonempty_text(layers->registration, "home"), layers->standard,
                                          refusal);
}

/** Adds language's layer item to running at the version its boot hint names, unless no hint names one; 0 out of memory. */
static int add_layer_item(cJSON *running, const char *cache, const char *language) {
    char *layer_id = runtime_language_host_id(language);
    int added = layer_id != NULL;
    if (added && cJSON_GetObjectItemCaseSensitive(running, layer_id) == NULL) {
        cJSON *refusal = NULL;
        cJSON *hint = runtime_layer_hint(cache, layer_id, &refusal);
        added = hint != NULL ? runtime_map_set(running, layer_id, runtime_json_text(hint, "host")) : refusal != NULL;
        cJSON_Delete(hint);
        cJSON_Delete(refusal);
    }
    spisor_memory_release(layer_id);
    return added;
}

/**
 * Adds to running the item of every other layer the loader's plugins run in; 0 when memory runs out.
 *
 * @implNote Only the front door's session start applies, so without them the references would never name another
 * layer's item, and updates.check would never repair a damaged copy of it.
 */
static int add_other_layer_items(start_context *context, const runtime_loader_layers *layers) {
    const cJSON *plugin;
    int added = 1;
    cJSON_ArrayForEach(plugin, layers->plugins) {
        const char *language = runtime_plugin_language(layers->catalog, plugin->string);
        if (added && language != NULL && strcmp(language, layers->front_door) != 0) {
            added = add_layer_item(context->running, context->cache, language);
        }
    }
    return added;
}

/**
 * Sets the run's identity from the front door runtime_read_front_door reads, and keeps the standard the layers read;
 * 0 with *refusal set as it or the layers' read refuses, or with it NULL when memory runs out.
 */
static int identified(start_context *context, cJSON **refusal) {
    runtime_loader_layers layers;
    if (!runtime_read_loader_layers(context->places, context->argument.host_id, &layers, refusal)) {
        return 0;
    }
    context->run_id = runtime_read_front_door(&layers, refusal) && has_required_plugins(context, &layers, refusal)
                          ? runtime_run_identity(context->argument.host_id, context->argument.layer_language,
                                                 layers.front_door)
                          : NULL;
    int completed = context->run_id != NULL &&
                    (!is_front_door_session(context) || layers.front_door == NULL ||
                     add_other_layer_items(context, &layers));
    context->standard = layers.standard;
    layers.standard = NULL;
    context->front_door = layers.front_door == NULL ? NULL : spisor_copy_text(layers.front_door);
    completed = completed && (layers.front_door == NULL || context->front_door != NULL);
    runtime_free_loader_layers(&layers);
    return completed;
}

static cJSON *strings_of(const cJSON *capabilities, const char *member) {
    const cJSON *strings = cJSON_GetObjectItemCaseSensitive(capabilities, member);
    return cJSON_IsArray(strings) ? cJSON_Duplicate(strings, 1) : cJSON_CreateArray();
}

static const char *located_manifest(const cJSON *located, const char *id) {
    const cJSON *found;
    cJSON_ArrayForEach(found, cJSON_GetObjectItemCaseSensitive(located, "located")) {
        if (strcmp(runtime_json_text(found, "id"), id) == 0) {
            return runtime_json_text(found, "manifest");
        }
    }
    return NULL;
}

/**
 * {language?, provides, consumes}: plugin id's catalog language, absent for a plugin the catalog does not list, and the
 * capabilities its manifest declares, none for a manifest that is not located or cannot be read, which the run refuses
 * by name once it reads it; NULL with *out_of_memory set when memory runs out.
 */
/** Whether a manifest's access holds a `network` entry of mode `route` with the target `any`, the grant routes asks. */
static int may_route(const cJSON *manifest) {
    const cJSON *entry;
    cJSON_ArrayForEach(entry, cJSON_GetObjectItemCaseSensitive(manifest, "access")) {
        const char *kind = runtime_json_text(entry, "kind");
        const char *mode = runtime_json_text(entry, "mode");
        const char *target = runtime_json_text(entry, "target");
        if (kind != NULL && mode != NULL && target != NULL && strcmp(kind, "network") == 0 &&
            strcmp(mode, "route") == 0 && strcmp(target, "any") == 0) {
            return 1;
        }
    }
    return 0;
}

static cJSON *described_plugin(const cJSON *catalog, const char *id, const char *manifest, int *out_of_memory) {
    cJSON *read = manifest == NULL ? NULL : runtime_read_node_json(manifest, out_of_memory);
    const cJSON *capabilities = cJSON_GetObjectItemCaseSensitive(read, "capabilities");
    cJSON *described = *out_of_memory ? NULL : cJSON_CreateObject();
    const char *language = runtime_plugin_language(catalog, id);
    int built = described != NULL &&
                (language == NULL || cJSON_AddStringToObject(described, "language", language) != NULL) &&
                runtime_add_owned(described, "provides", strings_of(capabilities, "provides")) &&
                runtime_add_owned(described, "consumes", strings_of(capabilities, "consumes")) &&
                cJSON_AddBoolToObject(described, "routes", may_route(read)) != NULL;
    cJSON_Delete(read);
    if (!built) {
        cJSON_Delete(described);
        *out_of_memory = 1;
        return NULL;
    }
    return described;
}

/** Whether the catalog lists id as a plugin, or does not list it, a reused run naming another layer's items. */
static int is_plugin_item(const cJSON *catalog, const char *id) {
    const char *kind = runtime_json_nonempty_text(runtime_updates_item(catalog, id), "kind");
    return kind == NULL || strcmp(kind, "plugin") == 0;
}

/** Each of plugins the catalog does not list as another kind, described as described_plugin says, by id; NULL when memory runs out. */
static cJSON *described_plugins(const char *cache, const cJSON *catalog, const cJSON *plugins) {
    cJSON *located = runtime_cache_locate_plugins(cache, plugins);
    cJSON *described = located == NULL ? NULL : cJSON_CreateObject();
    int out_of_memory = described == NULL;
    for (const cJSON *plugin = plugins == NULL ? NULL : plugins->child; !out_of_memory && plugin != NULL; plugin = plugin->next) {
        if (!is_plugin_item(catalog, plugin->string)) {
            continue;
        }
        cJSON *each = described_plugin(catalog, plugin->string, located_manifest(located, plugin->string),
                                       &out_of_memory);
        out_of_memory = out_of_memory || !runtime_add_owned(described, plugin->string, each);
    }
    cJSON_Delete(located);
    if (out_of_memory) {
        cJSON_Delete(described);
        return NULL;
    }
    return described;
}

static int is_written_in(const cJSON *plugin, const char *language) {
    const char *written = runtime_json_text(plugin, "language");
    return written != NULL && strcmp(written, language) == 0;
}

static int lists(const cJSON *strings, const char *text) {
    const cJSON *each;
    cJSON_ArrayForEach(each, strings) {
        if (cJSON_IsString(each) && strcmp(each->valuestring, text) == 0) {
            return 1;
        }
    }
    return 0;
}

/** The ids of every described plugin written in language, as an object of id to true; NULL when memory runs out. */
static cJSON *layer_plugins(const cJSON *described, const char *language) {
    cJSON *needed = cJSON_CreateObject();
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        if (needed != NULL && is_written_in(plugin, language) && cJSON_AddTrueToObject(needed, plugin->string) == NULL) {
            cJSON_Delete(needed);
            needed = NULL;
        }
    }
    return needed;
}

/** Adds to needed every plugin written in language that provides capability; 0 when memory runs out. */
static int add_providers(cJSON *needed, const cJSON *described, const char *capability, const char *language) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        int provides = is_written_in(plugin, language) &&
                       lists(cJSON_GetObjectItemCaseSensitive(plugin, "provides"), capability);
        if (provides && !cJSON_HasObjectItem(needed, plugin->string) &&
            cJSON_AddTrueToObject(needed, plugin->string) == NULL) {
            return 0;
        }
    }
    return 1;
}

/** Adds to needed every plugin written in language that may route others' requests; 0 when memory runs out. */
static int add_routes(cJSON *needed, const cJSON *described, const char *language) {
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        int routes =
            is_written_in(plugin, language) && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(plugin, "routes"));
        if (routes && !cJSON_HasObjectItem(needed, plugin->string) &&
            cJSON_AddTrueToObject(needed, plugin->string) == NULL) {
            return 0;
        }
    }
    return 1;
}

/**
 * What an action of action_plugin needs, as an object of id to true: it, when it is written in language, every plugin
 * written in language whose access lets it route others' requests, and every plugin written in language that
 * provides, transitively, a capability one of them consumes; NULL when memory runs out.
 *
 * @implNote A route steps between the other plugins' requests, so it runs wherever they do, though nothing consumes
 * it. A provider is appended behind the id being read, so the one walk reaches the providers it adds.
 */
static cJSON *action_needs(const cJSON *described, const char *action_plugin, const char *language) {
    const cJSON *action = cJSON_GetObjectItemCaseSensitive(described, action_plugin);
    cJSON *needed = cJSON_CreateObject();
    int built = needed != NULL &&
                (action == NULL || !is_written_in(action, language) ||
                 cJSON_AddTrueToObject(needed, action_plugin) != NULL) &&
                (action == NULL || !is_written_in(action, language) || add_routes(needed, described, language));
    for (const cJSON *id = built ? needed->child : NULL; built && id != NULL; id = id->next) {
        const cJSON *capability;
        cJSON_ArrayForEach(capability, cJSON_GetObjectItemCaseSensitive(
                                           cJSON_GetObjectItemCaseSensitive(described, id->string), "consumes")) {
            built = built && (!cJSON_IsString(capability) ||
                              add_providers(needed, described, capability->valuestring, language));
        }
    }
    if (!built) {
        cJSON_Delete(needed);
        return NULL;
    }
    return needed;
}

/**
 * 1 with *refusal set, or NULL when memory runs out, when a needed plugin consumes a capability no plugin written in
 * language provides and a plugin written in another language does; 0 otherwise.
 */
static int is_split(const cJSON *described, const cJSON *needed, const char *language, int in_process,
                    cJSON **refusal) {
    const cJSON *id;
    cJSON_ArrayForEach(id, needed) {
        const cJSON *capability;
        cJSON_ArrayForEach(capability, cJSON_GetObjectItemCaseSensitive(
                                           cJSON_GetObjectItemCaseSensitive(described, id->string), "consumes")) {
            const char *name = cJSON_GetStringValue(capability);
            const cJSON *elsewhere = name == NULL ? NULL : runtime_provider_elsewhere(described, name, language);
            if (elsewhere != NULL) {
                *refusal = runtime_uncrossed_refusal(id->string, language, name, elsewhere, in_process);
                return 1;
            }
        }
    }
    return 0;
}

/** plugins less every id needed does not name; NULL when memory runs out. */
static cJSON *narrowed(const cJSON *plugins, const cJSON *needed) {
    cJSON *kept = cJSON_CreateObject();
    for (const cJSON *plugin = plugins == NULL ? NULL : plugins->child; kept != NULL && plugin != NULL; plugin = plugin->next) {
        if (cJSON_HasObjectItem(needed, plugin->string) && !runtime_map_set(kept, plugin->string, plugin->valuestring)) {
            cJSON_Delete(kept);
            kept = NULL;
        }
    }
    return kept;
}

/**
 * A refusal of an action of plugin, described in another layer than language's or in none, naming both; NULL when
 * memory runs out.
 */
static cJSON *misplaced_action_refusal(const char *plugin, const cJSON *described, const char *language) {
    const char *own = runtime_json_text(described, "language");
    const char *parts[6] = {plugin, " runs in the ", own, " layer, so its action cannot run in the ", language,
                            " layer this run was started for"};
    const char *unlisted[2] = {plugin, " is listed in no catalog source as a plugin, so no layer runs its action"};
    const char *fix_parts[3] = {"start the action in the ", own, " layer, as spisor-host action does"};
    const char *unlisted_fix[3] = {"add a catalog source listing ", plugin, ", then run the action again"};
    char *fix = runtime_cache_text(own == NULL ? unlisted_fix : fix_parts, 3);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(own == NULL ? unlisted : parts, own == NULL ? 2 : 6, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** 1 with *refusal set, or NULL when memory runs out, when action_plugin is described in another layer; 0 otherwise. */
static int is_misplaced_action(const cJSON *described, const char *action_plugin, const char *language,
                               cJSON **refusal) {
    const cJSON *action = action_plugin == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(described, action_plugin);
    if (action == NULL || is_written_in(action, language)) {
        return 0;
    }
    *refusal = misplaced_action_refusal(action_plugin, action, language);
    return 1;
}

static cJSON *current_catalog(const start_context *context, cJSON **refusal) {
    return runtime_layer_catalog(context->state, context->cache, context->portable, context->settings, refusal);
}

/** Whether the start may cross into other layers: a SERVE session start beside the others, never in-process. */
static int may_cross(const start_context *context) {
    return context->argument.session && !context->argument.in_process && context->argument.action_plugin == NULL;
}

static int crosses(const cJSON *crossings) {
    return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(crossings, "imports")) > 0 ||
           cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(crossings, "exports")) > 0;
}

/**
 * The session's wire record as this layer reads it: made by the front door's session start when any layer of the
 * session exports, before any other layer starts, else read; NULL with *refusal set as those refuse, or with it NULL
 * when memory runs out or there is none to make.
 */
static cJSON *session_wire(const start_context *context, const cJSON *plan, const cJSON *crossings, cJSON **refusal) {
    const cJSON *exporting = cJSON_GetObjectItemCaseSensitive(crossings, "exporting");
    const char *run_record = runtime_json_text(plan, "runRecord");
    if (!is_front_door_session(context)) {
        return crosses(crossings) ? runtime_read_session_wire(context->state, context->argument.host_id, refusal)
                                  : NULL;
    }
    if (cJSON_GetArraySize(exporting) == 0) {
        return NULL;
    }
    if (run_record == NULL) {
        *refusal = runtime_refusal("the session's run was not recorded, so its layers have nothing to cross through",
                                   WRITABLE_STATE_FIX);
        return NULL;
    }
    return runtime_make_session_wire(context->state, context->argument.host_id, run_record, exporting, refusal);
}

/** The endpoint the wire record names for language's layer; NULL with *refusal set when it names none. */
static const char *endpoint_of(const cJSON *wire, const char *language, cJSON **refusal) {
    const char *endpoint = runtime_json_text(cJSON_GetObjectItemCaseSensitive(wire, "endpoints"), language);
    if (endpoint == NULL) {
        const char *parts[3] = {"the session's crossings name no endpoint for its ", language, " layer"};
        *refusal = runtime_cache_refusal(parts, 3, "start the loader again with spisor-host launch");
    }
    return endpoint;
}

/** {capabilities, endpoint}: what this layer serves, where; NULL with *refusal set or out of memory. */
static cJSON *planned_export(const start_context *context, const cJSON *capabilities, const cJSON *wire,
                             cJSON **refusal) {
    const char *endpoint = endpoint_of(wire, context->argument.layer_language, refusal);
    cJSON *export = endpoint == NULL ? NULL : cJSON_CreateObject();
    if (export != NULL && (!runtime_add_owned(export, "capabilities", cJSON_Duplicate(capabilities, 1)) ||
                           cJSON_AddStringToObject(export, "endpoint", endpoint) == NULL)) {
        cJSON_Delete(export);
        export = NULL;
    }
    return export;
}

/** {endpoint, layer, identity, capabilities}: where import's layer listens and the identity it publishes under. */
static cJSON *planned_import(const start_context *context, const cJSON *import, const cJSON *wire, cJSON **refusal) {
    const char *layer = runtime_json_text(import, "layer");
    const char *endpoint = endpoint_of(wire, layer, refusal);
    char *identity = endpoint == NULL ? NULL
                                      : runtime_run_identity(context->argument.host_id, layer, context->front_door);
    cJSON *planned = identity == NULL ? NULL : cJSON_CreateObject();
    int built = planned != NULL && cJSON_AddStringToObject(planned, "endpoint", endpoint) != NULL &&
                cJSON_AddStringToObject(planned, "layer", layer) != NULL &&
                cJSON_AddStringToObject(planned, "identity", identity) != NULL &&
                runtime_add_owned(planned, "capabilities",
                                  cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(import, "capabilities"), 1));
    if (!built) {
        cJSON_Delete(planned);
        planned = NULL;
    }
    spisor_memory_release(identity);
    return planned;
}

static int add_planned_imports(const start_context *context, cJSON *planned, const cJSON *crossings, const cJSON *wire,
                               cJSON **refusal) {
    cJSON *imports = cJSON_AddArrayToObject(planned, "imports");
    const cJSON *import;
    cJSON_ArrayForEach(import, (imports == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(crossings, "imports"))) {
        cJSON *each = planned_import(context, import, wire, refusal);
        if (each == NULL || !cJSON_AddItemToArray(imports, each)) {
            cJSON_Delete(each);
            return 0;
        }
    }
    return imports != NULL;
}

static int add_planned_exports(const start_context *context, cJSON *planned, const cJSON *crossings, const cJSON *wire,
                               cJSON **refusal) {
    const cJSON *capabilities = cJSON_GetObjectItemCaseSensitive(crossings, "exports");
    cJSON *exports = cJSON_AddArrayToObject(planned, "exports");
    cJSON *export = exports == NULL || cJSON_GetArraySize(capabilities) == 0
                        ? NULL
                        : planned_export(context, capabilities, wire, refusal);
    if (export != NULL && !cJSON_AddItemToArray(exports, export)) {
        cJSON_Delete(export);
        return 0;
    }
    return exports != NULL && (cJSON_GetArraySize(capabilities) == 0 || export != NULL);
}

/** {secret, since, exports, imports}: the crossings of this layer through the session's wire record. */
static cJSON *planned_crossings(const start_context *context, const cJSON *crossings, const cJSON *wire,
                                cJSON **refusal) {
    cJSON *planned = cJSON_CreateObject();
    int built = planned != NULL && cJSON_AddStringToObject(planned, "secret", runtime_json_text(wire, "secret")) != NULL &&
                cJSON_AddNumberToObject(planned, "since",
                                        cJSON_GetObjectItemCaseSensitive(wire, "madeAt")->valuedouble) != NULL &&
                add_planned_exports(context, planned, crossings, wire, refusal) &&
                add_planned_imports(context, planned, crossings, wire, refusal);
    if (!built) {
        cJSON_Delete(planned);
        return NULL;
    }
    return planned;
}

/**
 * Adds to plan what this layer serves to other layers and uses from them, for a start that may cross; 1 with nothing
 * added for one that crosses nothing, 0 with *refusal set as runtime_plan_crossings or the session's wire record
 * refuses, or with it NULL when memory runs out.
 */
static int add_crossings(const start_context *context, cJSON *plan, const cJSON *described, cJSON **refusal) {
    runtime_crossing_session session = {described, context->argument.layer_language, context->cache};
    cJSON *crossings = runtime_plan_crossings(&session, refusal);
    cJSON *wire = crossings == NULL ? NULL : session_wire(context, plan, crossings, refusal);
    int needs_wire = crossings != NULL && (crosses(crossings) ||
                                           (is_front_door_session(context) &&
                                            cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(crossings, "exporting")) > 0));
    cJSON *planned = wire == NULL || !crosses(crossings) ? NULL : planned_crossings(context, crossings, wire, refusal);
    int added = crossings != NULL && (!needs_wire || wire != NULL) &&
                (!crosses(crossings) || (planned != NULL && runtime_add_owned(plan, "crossings", planned)));
    cJSON_Delete(wire);
    cJSON_Delete(crossings);
    return added;
}

/**
 * Narrows plan's plugins to what the start's layer runs and sets the run's identity; 0 with *refusal set as
 * hosts.start says, or with it NULL when memory runs out.
 */
static int layered(start_context *context, cJSON *plan, cJSON **refusal) {
    const char *language = context->argument.layer_language;
    const char *action_plugin = context->argument.action_plugin;
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(plan, "plugins");
    cJSON *catalog = current_catalog(context, refusal);
    int out_of_memory = 0;
    int hosted = catalog != NULL && runtime_language_host_item(catalog, language, &out_of_memory) != NULL;
    cJSON *described = !hosted ? NULL : described_plugins(context->cache, catalog, plugins);
    int misplaced = described != NULL && is_misplaced_action(described, action_plugin, language, refusal);
    cJSON *needed = described == NULL || misplaced ? NULL
                    : action_plugin == NULL        ? layer_plugins(described, language)
                                                   : action_needs(described, action_plugin, language);
    int split = needed != NULL && (may_cross(context) ? !add_crossings(context, plan, described, refusal)
                                                      : is_split(described, needed, language,
                                                                 context->argument.in_process, refusal));
    if (catalog != NULL && !hosted && !out_of_memory) {
        *refusal = runtime_unhosted_language_refusal(language);
    }
    cJSON *kept = needed == NULL || split ? NULL : narrowed(plugins, needed);
    int replaced = kept != NULL && cJSON_ReplaceItemInObjectCaseSensitive(plan, "plugins", kept);
    if (kept != NULL && !replaced) {
        cJSON_Delete(kept);
    }
    cJSON_Delete(needed);
    cJSON_Delete(described);
    cJSON_Delete(catalog);
    return replaced;
}

/**
 * The timers of a session start, checking for updates only in the layer holding the front door.
 *
 * @implNote Two layers checking at once would each schedule and fetch the same versions into one cache, so the update
 * check belongs to one run per session, the one running as the host's own identity.
 */
static cJSON *timers(const start_context *context) {
    int checks = strcmp(context->run_id, context->argument.host_id) == 0;
    cJSON *timers = cJSON_CreateObject();
    int built = timers != NULL &&
                cJSON_AddNumberToObject(timers, "recordRunMilliseconds", RUNTIME_DEFAULT_CHECK_MILLISECONDS) != NULL &&
                cJSON_AddNumberToObject(timers, "pruneFailuresBeforeExit", RUNTIME_PRUNE_FAILURES_BEFORE_EXIT) != NULL &&
                cJSON_AddNumberToObject(timers, "updateCheckMilliseconds",
                                        checks ? RUNTIME_UPDATE_CHECK_MILLISECONDS : 0) != NULL;
    if (!built) {
        cJSON_Delete(timers);
        return NULL;
    }
    return timers;
}

/** The registration's identity at the version plan runs the host at, else the one it is registered at. */
static cJSON *running_identity(const start_context *context, const cJSON *plan) {
    const char *planned_version =
        runtime_json_text(cJSON_GetObjectItemCaseSensitive(plan, "run"), context->argument.host_id);
    cJSON *identity = cJSON_Duplicate(context->identity, 1);
    cJSON *version = identity == NULL || planned_version == NULL ? NULL : cJSON_CreateString(planned_version);
    if (planned_version != NULL &&
        (version == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(identity, "version", version))) {
        cJSON_Delete(version);
        cJSON_Delete(identity);
        return NULL;
    }
    return identity;
}

/**
 * The answer of a start that planned plan, taking plan. When the answer cannot be built the run record plan wrote is
 * removed before plan is freed, so a start answers OUT_OF_MEMORY only with no run record of its own left.
 *
 * @implNote plan is attached last under a constant key, which allocates nothing, so nothing can fail after it.
 */
static cJSON *answer_of(const start_context *context, cJSON *plan, int reused) {
    cJSON *answer = cJSON_CreateObject();
    int built = answer != NULL && runtime_add_owned(answer, "places", cJSON_Duplicate(context->places, 1)) &&
                runtime_add_owned(answer, "identity", running_identity(context, plan)) &&
                runtime_add_owned(answer, "settings", cJSON_Duplicate(context->settings, 1)) &&
                cJSON_AddBoolToObject(answer, "reusedRecordedRun", reused) != NULL &&
                (!context->argument.session || runtime_add_owned(answer, "timers", timers(context))) &&
                cJSON_AddBoolToObject(answer, "noColor", runtime_environment_asks_no_color(context->argument.environment)) != NULL &&
                cJSON_AddStringToObject(answer, "runId", context->run_id) != NULL &&
                (context->standard == NULL ||
                 runtime_add_owned(answer, "standard", cJSON_Duplicate(context->standard, 1))) &&
                cJSON_AddItemToObjectCS(answer, "plan", plan);
    if (!built) {
        runtime_hosts_start_undo(plan);
        cJSON_Delete(plan);
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static void free_context(start_context *context) {
    cJSON_Delete(context->places);
    cJSON_Delete(context->identity);
    cJSON_Delete(context->settings);
    cJSON_Delete(context->running);
    spisor_memory_release(context->run_id);
    cJSON_Delete(context->standard);
    spisor_memory_release(context->front_door);
}

/**
 * Publishes a session start's refusal to its ready record, so a launch waiting on the host reads why it
 * will not serve rather than timing out.
 *
 * @implNote Best effort: the start is refused either way, and a publication that fails must not hide why.
 * A refusal before the places resolve has nowhere to publish, and a start that is not the session start
 * has no launch waiting on it. A refusal before the run's identity is set goes to the identity
 * runtime_read_run_identity reads, so it never lands on another layer's record, and to the host's own only when that
 * cannot be read, as no layer could then start.
 */
static void publish_refusal(const start_context *context, const cJSON *refusal) {
    if (context->argument.session && !context->argument.in_process && context->state != NULL && refusal != NULL) {
        char *identity = context->run_id != NULL ? NULL
                                                 : runtime_read_run_identity(context->places, context->argument.host_id,
                                                                             context->argument.layer_language);
        const char *published = context->run_id != NULL ? context->run_id
                                : identity != NULL       ? identity
                                                         : context->argument.host_id;
        runtime_publish_ready_refusal(context->state, published, refusal);
        spisor_memory_release(identity);
    }
}

cJSON *runtime_hosts_start(const runtime_hosts_start_request *request, cJSON **refusal) {
    start_context context;
    memset(&context, 0, sizeof context);
    cJSON *answer = NULL;
    *refusal = NULL;
    context.argument = *request;
    if (is_usable_request(request, refusal) && prepare(&context, refusal) && identified(&context, refusal)) {
        int reused = 0;
        cJSON *plan = planned(&context, &reused, refusal);
        if (plan != NULL && !layered(&context, plan, refusal)) {
            runtime_hosts_start_undo(plan);
            cJSON_Delete(plan);
            plan = NULL;
        }
        answer = plan == NULL ? NULL : answer_of(&context, plan, reused);
    }
    if (answer == NULL) {
        publish_refusal(&context, *refusal);
    }
    free_context(&context);
    return answer;
}


void runtime_hosts_start_undo(const cJSON *plan) {
    spisor_remove_file_in_place(runtime_json_text(plan, "runRecord"));
}
