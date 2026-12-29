#include "layers_look.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "cache_installed.h"
#include "config.h"
#include "front_door_choices.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "layer_look.h"
#include "session_list.h"
#include "session_repairs.h"
#include "session_wire.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

/** Whether the process last seen as seen, NULL for none, is the one that look found at endpoint, NULL for none. */
static int is_same_run(const cJSON *seen, const runtime_layer_look *look, const char *endpoint) {
    double started = runtime_number_or_nan(seen, "started");
    const char *known = runtime_json_text(seen, "endpoint");
    return seen != NULL && runtime_number_or_nan(seen, "process") == look->pid &&
           (isnan(started) || isnan(look->started) || started == look->started) &&
           strcmp(known == NULL ? "" : known, endpoint == NULL ? "" : endpoint) == 0;
}

/** The number of the run that look found of language, raised in seen when it is another one; 0 when memory runs out. */
static int run_of(cJSON *seen, const char *language, const runtime_layer_look *look, const char *endpoint) {
    const cJSON *before = member(seen, language);
    double known = before == NULL ? 0 : runtime_number_or_nan(before, "run");
    if (is_same_run(before, look, endpoint)) {
        return (int)known;
    }
    cJSON *found = cJSON_CreateObject();
    int is_built = cJSON_AddNumberToObject(found, "process", look->pid) != NULL &&
                   (isnan(look->started) || cJSON_AddNumberToObject(found, "started", look->started) != NULL) &&
                   runtime_json_add_text(found, "endpoint", endpoint) &&
                   cJSON_AddNumberToObject(found, "run", known + 1) != NULL;
    cJSON_DeleteItemFromObjectCaseSensitive(seen, language);
    if (!is_built || !cJSON_AddItemToObject(seen, language, found)) {
        cJSON_Delete(found);
        return 0;
    }
    return (int)known + 1;
}

/** Whether language's layer could not be started at all as the session opened. */
static int is_unstartable(const runtime_layers_session *session, const char *language) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->starts) {
        if (member(layer, "refused") != NULL && strcmp(runtime_json_text(layer, "language"), language) == 0) {
            return 1;
        }
    }
    return 0;
}

static runtime_layers_standing standing_of(const runtime_layers_session *session, const char *language,
                                           const cJSON *wire, const runtime_layer_look *look) {
    runtime_repair_state repair = runtime_repair_of(wire, language);
    if (repair == RUNTIME_REPAIR_AWAY || is_unstartable(session, language)) {
        return RUNTIME_LAYERS_STAYS_AWAY;
    }
    int is_there = look->life == LAYER_READY || look->life == LAYER_SILENT;
    return repair == RUNTIME_REPAIR_NONE && is_there ? RUNTIME_LAYERS_SERVES : RUNTIME_LAYERS_AWAITED;
}

/** Adds the layer to layers with the number of its run, 0 for memory that ran out; 0 then. */
static int add_layer(cJSON *layers, const char *language, int run) {
    cJSON *layer = cJSON_CreateObject();
    int is_built = run > 0 && runtime_json_add_text(layer, "language", language) &&
                   cJSON_AddNumberToObject(layer, "run", run) != NULL;
    if (!is_built || !cJSON_AddItemToArray(layers, layer)) {
        cJSON_Delete(layer);
        return 0;
    }
    return 1;
}

/**
 * The place of the session, read from what it was opened with.
 *
 * @implNote Never from `launch`, whose layers the watch replaces while a look reads.
 */
static runtime_session_place place_of(const runtime_layers_session *session) {
    return (runtime_session_place){session->place.state, session->loader_id,
                                   runtime_json_text(cJSON_GetArrayItem(session->starts, 0), "language"),
                                   session->place.environment};
}

/** Looks at language's layer: its standing into standings, and into layers when it serves; 0 when memory runs out. */
static int look_at_one(runtime_layers_session *session, const char *language, const cJSON *wire, cJSON *layers,
                       cJSON *standings) {
    runtime_session_place place = place_of(session);
    char *identity = runtime_run_identity(session->loader_id, language, place.front_door);
    runtime_layer_look look;
    if (identity == NULL || !runtime_look_at_layer(session->place.state, identity, &look)) {
        spisor_memory_release(identity);
        return 0;
    }
    runtime_layers_standing standing = standing_of(session, language, wire, &look);
    int added = cJSON_AddNumberToObject(standings, language, standing) != NULL &&
                (standing != RUNTIME_LAYERS_SERVES ||
                 add_layer(layers, language,
                           run_of(session->seen, language, &look, runtime_layer_endpoint(wire, language))));
    runtime_end_look(&look);
    spisor_memory_release(identity);
    return added;
}

static int add_plugin(cJSON *plugins, const char *id, int standing, const cJSON *offers) {
    cJSON *plugin = cJSON_CreateObject();
    int is_built = runtime_json_add_text(plugin, "id", id) &&
                   cJSON_AddNumberToObject(plugin, "standing", standing) != NULL &&
                   (offers == NULL || runtime_add_owned(plugin, "offers", cJSON_Duplicate(offers, 1)));
    if (!is_built || !cJSON_AddItemToArray(plugins, plugin)) {
        cJSON_Delete(plugin);
        return 0;
    }
    return 1;
}

/** Adds what the session was to run, each plugin standing as its layer does; 0 when memory runs out. */
static int add_planned(runtime_layers_session *session, const cJSON *planned, const cJSON *wire, cJSON *looked) {
    cJSON *standings = cJSON_CreateObject();
    int added = standings != NULL;
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, planned) {
        const char *language = runtime_json_text(plugin, "language");
        added = added && (language == NULL || member(standings, language) != NULL ||
                          look_at_one(session, language, wire, cJSON_GetObjectItemCaseSensitive(looked, "layers"),
                                      standings));
        int standing = language == NULL || !added ? RUNTIME_LAYERS_STAYS_AWAY : member(standings, language)->valueint;
        added = added && add_plugin(cJSON_GetObjectItemCaseSensitive(looked, "plugins"), plugin->string, standing,
                                    member(plugin, "provides"));
    }
    cJSON_Delete(standings);
    return added;
}

/** {id: true} of the plugins the settings enable by now, empty while they cannot be read; NULL when memory runs out. */
static cJSON *enabled_now(const runtime_layers_session *session) {
    cJSON *refusal = NULL;
    cJSON *settings = runtime_ecosystem_settings_values(runtime_json_text(session->registration, "home"),
                                                        session->place.portable, &refusal);
    if (refusal != NULL) {
        cJSON_Delete(refusal);
        return cJSON_CreateObject();
    }
    cJSON *own = settings == NULL ? NULL
                                  : runtime_settings_of_host(settings, session->registration, session->place.cache);
    cJSON *enabled = own == NULL ? NULL : runtime_chosen_plugins(own);
    cJSON_Delete(own);
    cJSON_Delete(settings);
    return enabled;
}

/** Adds the plugin id that was enabled since, *installed being read when it is still NULL; 0 when memory runs out. */
static int add_since(const runtime_layers_session *session, const char *id, cJSON **installed, cJSON *plugins) {
    int out_of_memory = 0;
    *installed = *installed == NULL ? runtime_cache_installed_bundles(session->place.cache) : *installed;
    if (*installed == NULL) {
        return 0;
    }
    cJSON *described = runtime_describe_installed(session->place.cache, *installed, id, &out_of_memory);
    int standing = described == NULL ? RUNTIME_LAYERS_NOT_INSTALLED : RUNTIME_LAYERS_INSTALLED_SINCE;
    int added = !out_of_memory && add_plugin(plugins, id, standing, member(described, "provides"));
    cJSON_Delete(described);
    return added;
}

/**
 * Adds each plugin enabled by now that planned does not have; 0 when memory runs out.
 *
 * @implNote What is installed is read only for such a one, since that checks the files of every bundle.
 */
static int add_enabled_since(const runtime_layers_session *session, const cJSON *planned, cJSON *plugins) {
    cJSON *enabled = enabled_now(session);
    cJSON *installed = NULL;
    int added = enabled != NULL;
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, enabled) {
        added = added && (member(planned, plugin->string) != NULL ||
                          add_since(session, plugin->string, &installed, plugins));
    }
    cJSON_Delete(installed);
    cJSON_Delete(enabled);
    return added;
}

/** The wire record of the session, NULL for none, as where no layer runs; 0 when memory runs out. */
static int read_wire(const runtime_layers_session *session, cJSON **wire) {
    runtime_session_place place = place_of(session);
    int out_of_memory = 0;
    *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    return !out_of_memory;
}

cJSON *runtime_look_at_layers(runtime_layers_session *session) {
    int out_of_memory = 0;
    cJSON *wire = NULL;
    cJSON *list = runtime_session_list(session->place.state, session->loader_id, &out_of_memory);
    const cJSON *planned = member(list, "planned");
    cJSON *looked = cJSON_CreateObject();
    cJSON *layers = cJSON_AddArrayToObject(looked, "layers");
    cJSON *plugins = cJSON_AddArrayToObject(looked, "plugins");
    int is_whole = !out_of_memory && layers != NULL && plugins != NULL && read_wire(session, &wire) &&
                   add_planned(session, planned, wire, looked) && add_enabled_since(session, planned, plugins);
    cJSON_Delete(wire);
    cJSON_Delete(list);
    if (!is_whole) {
        cJSON_Delete(looked);
        looked = NULL;
    }
    return looked;
}
