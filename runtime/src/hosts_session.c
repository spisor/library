#include "hosts_session.h"
#include "allocation.h"

#include <string.h>

#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "cache_locate.h"
#include "cache_marker.h"
#include "cache_refusal.h"
#include "file_times.h"
#include "host_path.h"
#include "session_repairs.h"

#define WAITING_FIX "close every window of the loader, then start it again"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static int crosses(const cJSON *crossings) {
    return cJSON_GetArraySize(member(crossings, "imports")) > 0 || cJSON_GetArraySize(member(crossings, "exports")) > 0;
}

/** {<language>: run} of every layer the session's plugins need exporting, as this start plans it; NULL out of memory. */
static cJSON *needed_runs(const runtime_crossing_session *session, const cJSON *versions, const cJSON *exporting) {
    cJSON *needs = cJSON_CreateObject();
    const cJSON *exports;
    cJSON_ArrayForEach(exports, exporting) {
        if (needs != NULL && !runtime_add_owned(needs, exports->string,
                                                runtime_layer_run(session, exports->string, versions, exports))) {
            cJSON_Delete(needs);
            needs = NULL;
        }
    }
    return needs;
}

static int add_text(cJSON *texts, const char *text) {
    cJSON *item = cJSON_CreateString(text);
    if (item == NULL || !cJSON_AddItemToArray(texts, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return 1;
}

/** Every exporting language of the session, whose endpoints the front door's start names; NULL out of memory. */
static cJSON *exporting_languages(const cJSON *crossings) {
    cJSON *languages = cJSON_CreateArray();
    const cJSON *each;
    cJSON_ArrayForEach(each, member(crossings, "exporting")) {
        if (languages != NULL && !add_text(languages, each->string)) {
            cJSON_Delete(languages);
            languages = NULL;
        }
    }
    return languages;
}

/** The front door's session settled around what this start needs of the layers that live; 0 as the settling answers. */
static int is_settled(const runtime_session_place *place, const runtime_crossing_session *session, const cJSON *plan,
                      const cJSON *crossings, cJSON **refusal) {
    cJSON *needs = needed_runs(session, member(plan, "plugins"), member(crossings, "exporting"));
    int settled = needs != NULL && runtime_settle_session_wire(place, needs, refusal);
    cJSON_Delete(needs);
    return settled;
}

/** The wire record naming every endpoint the front door plans with; NULL with *refusal set or out of memory. */
static cJSON *made_wire(const runtime_session_place *place, const cJSON *crossings, cJSON **refusal) {
    cJSON *languages = exporting_languages(crossings);
    cJSON *wire = languages == NULL ? NULL : runtime_make_session_wire(place, languages, refusal);
    cJSON_Delete(languages);
    return wire;
}

/**
 * {<language>: true} of each other layer this one cannot import from: wire names no endpoint of it, or the session goes
 * on without it, so that nothing may ever listen where wire has it.
 */
static cJSON *unreachable_layers(const runtime_crossing_session *session, const cJSON *wire) {
    cJSON *unreachable = cJSON_CreateObject();
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, session->described) {
        const char *language = runtime_json_text(plugin, "language");
        int added = language == NULL || strcmp(language, session->language) == 0 || member(unreachable, language) != NULL ||
                    (member(member(wire, "endpoints"), language) != NULL &&
                     runtime_repair_of(wire, language) == RUNTIME_REPAIR_NONE);
        if (unreachable != NULL && !added && cJSON_AddTrueToObject(unreachable, language) == NULL) {
            cJSON_Delete(unreachable);
            unreachable = NULL;
        }
    }
    return unreachable;
}

/** The ids of the plugins written in language, joined, freed; NULL when memory runs out. */
static char *joined_plugins(const cJSON *described, const char *language) {
    char *joined = runtime_cache_text(&(const char *){""}, 1);
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        const char *written = runtime_json_text(plugin, "language");
        if (joined != NULL && written != NULL && strcmp(written, language) == 0) {
            const char *parts[3] = {joined, joined[0] == 0 ? "" : ", ", plugin->string};
            char *longer = runtime_cache_text(parts, 3);
            spisor_memory_release(joined);
            joined = longer;
        }
    }
    return joined;
}

/** The refusal of a layer other layers would call, whose session was formed without it, marked `waits`. */
static cJSON *waiting_refusal(const runtime_session_place *place, const runtime_crossing_session *session) {
    char *plugins = joined_plugins(session->described, session->language);
    const char *parts[7] = {"until every window of ", place->host_id, " is closed, its session goes on without ", plugins,
                            ": it was started when there was no ", session->language, " layer"};
    cJSON *refusal = plugins == NULL ? NULL : runtime_cache_refusal(parts, 7, WAITING_FIX);
    if (refusal != NULL && cJSON_AddTrueToObject(refusal, "waits") == NULL) {
        cJSON_Delete(refusal);
        refusal = NULL;
    }
    spisor_memory_release(plugins);
    return refusal;
}

static const char *endpoint_of(const cJSON *wire, const char *language) {
    return runtime_json_text(member(wire, "endpoints"), language);
}

static char *identity_of(const runtime_session_place *place, const char *language) {
    return runtime_run_identity(place->host_id, language, place->front_door);
}

/** {endpoint, layer, identity, capabilities, required} of import; NULL when memory runs out. */
static cJSON *planned_import(const runtime_session_place *place, const cJSON *import, const cJSON *wire) {
    const char *layer = runtime_json_text(import, "layer");
    char *identity = identity_of(place, layer);
    cJSON *planned = identity == NULL ? NULL : cJSON_CreateObject();
    int built = planned != NULL && cJSON_AddStringToObject(planned, "endpoint", endpoint_of(wire, layer)) != NULL &&
                cJSON_AddStringToObject(planned, "layer", layer) != NULL &&
                cJSON_AddStringToObject(planned, "identity", identity) != NULL &&
                runtime_add_owned(planned, "capabilities", cJSON_Duplicate(member(import, "capabilities"), 1)) &&
                runtime_add_owned(planned, "required", cJSON_Duplicate(member(import, "required"), 1));
    if (!built) {
        cJSON_Delete(planned);
        planned = NULL;
    }
    spisor_memory_release(identity);
    return planned;
}

static int add_item(cJSON *array, cJSON *item) {
    if (item == NULL || !cJSON_AddItemToArray(array, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return 1;
}

static int add_imports(const runtime_session_place *place, cJSON *planned, const cJSON *crossings, const cJSON *wire) {
    cJSON *imports = cJSON_AddArrayToObject(planned, "imports");
    const cJSON *import;
    int added = imports != NULL;
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        added = added && add_item(imports, planned_import(place, import, wire));
    }
    return added;
}

static cJSON *planned_export(const cJSON *capabilities, const char *endpoint) {
    cJSON *export = cJSON_CreateObject();
    if (export != NULL && (!runtime_add_owned(export, "capabilities", cJSON_Duplicate(capabilities, 1)) ||
                           cJSON_AddStringToObject(export, "endpoint", endpoint) == NULL)) {
        cJSON_Delete(export);
        export = NULL;
    }
    return export;
}

static int add_exports(cJSON *planned, const char *language, const cJSON *crossings, const cJSON *wire) {
    const cJSON *capabilities = member(crossings, "exports");
    cJSON *exports = cJSON_AddArrayToObject(planned, "exports");
    return exports != NULL && (cJSON_GetArraySize(capabilities) == 0 ||
                               add_item(exports, planned_export(capabilities, runtime_layer_endpoint(wire, language))));
}

static int add_importers(const runtime_session_place *place, cJSON *planned, const cJSON *crossings) {
    cJSON *importers = cJSON_AddArrayToObject(planned, "importers");
    const cJSON *importer;
    int added = importers != NULL;
    cJSON_ArrayForEach(importer, member(crossings, "importers")) {
        char *identity = added ? identity_of(place, importer->valuestring) : NULL;
        added = identity != NULL && add_text(importers, identity);
        spisor_memory_release(identity);
    }
    return added;
}

/** Adds to build when each located plugin finished installing, 0 where that cannot be read; 0 when memory runs out. */
static int add_installs(cJSON *build, const cJSON *located) {
    const cJSON *found;
    cJSON_ArrayForEach(found, member(located, "located")) {
        const char *directory = runtime_json_text(found, "directory");
        char *marker = directory == NULL ? NULL : runtime_joined(directory, RUNTIME_INSTALL_MARKER);
        double installed = 0;
        int out_of_memory = directory != NULL && marker == NULL;
        if (marker != NULL && !runtime_own_change(marker, &installed, &out_of_memory)) {
            installed = 0;
        }
        spisor_memory_release(marker);
        if (out_of_memory || cJSON_AddNumberToObject(build, runtime_json_text(found, "id"), installed) == NULL) {
            return 0;
        }
    }
    return 1;
}

/** A text of what run runs and when its plugins were installed, freed with cJSON_free; NULL when memory runs out. */
static char *build_of(const runtime_crossing_session *session, const cJSON *run) {
    cJSON *located = runtime_cache_locate_plugins(session->cache, member(run, "plugins"));
    cJSON *build = located == NULL ? NULL : cJSON_CreateObject();
    int built = build != NULL && add_installs(build, located) &&
                runtime_add_owned(build, "host", cJSON_Duplicate(member(run, "host"), 1)) &&
                runtime_add_owned(build, "libraries", cJSON_Duplicate(member(run, "libraries"), 1)) &&
                runtime_add_owned(build, "plugins", cJSON_Duplicate(member(run, "plugins"), 1));
    char *text = built ? cJSON_PrintUnformatted(build) : NULL;
    cJSON_Delete(build);
    cJSON_Delete(located);
    return text;
}

static int add_run(cJSON *published, const runtime_crossing_session *session, const cJSON *plan, const cJSON *exports) {
    cJSON *run = runtime_layer_run(session, session->language, member(plan, "plugins"), exports);
    char *build = run == NULL ? NULL : build_of(session, run);
    int added = build != NULL && cJSON_AddStringToObject(published, "build", build) != NULL;
    cJSON_free(build);
    if (!added) {
        cJSON_Delete(run);
        return 0;
    }
    return runtime_add_owned(published, "run", run);
}

/** What the layer publishes of itself, as session_layers.h reads it; NULL when memory runs out. */
static cJSON *published_session(const runtime_crossing_session *session, const cJSON *plan, const cJSON *crossings,
                                const cJSON *wire) {
    const char *language = session->language;
    const cJSON *exports = member(member(crossings, "exporting"), language);
    cJSON *published = cJSON_CreateObject();
    cJSON *imports = published == NULL ? NULL : cJSON_AddArrayToObject(published, "imports");
    cJSON *required = imports == NULL ? NULL : cJSON_AddArrayToObject(published, "required");
    const cJSON *import;
    int built = required != NULL &&
                (exports == NULL ||
                 cJSON_AddStringToObject(published, "listens", runtime_layer_endpoint(wire, language)) != NULL) &&
                add_run(published, session, plan, exports);
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        const char *endpoint = endpoint_of(wire, runtime_json_text(import, "layer"));
        built = built && add_text(imports, endpoint) &&
                (cJSON_GetArraySize(member(import, "required")) == 0 || add_text(required, endpoint));
    }
    if (!built) {
        cJSON_Delete(published);
        return NULL;
    }
    return published;
}

static cJSON *planned_crossings(const runtime_session_place *place, const runtime_crossing_session *session,
                                const cJSON *plan, const cJSON *crossings, const cJSON *wire) {
    cJSON *planned = cJSON_CreateObject();
    int built = planned != NULL && cJSON_AddStringToObject(planned, "secret", runtime_json_text(wire, "secret")) != NULL &&
                add_exports(planned, session->language, crossings, wire) &&
                add_imports(place, planned, crossings, wire) && add_importers(place, planned, crossings) &&
                cJSON_AddBoolToObject(planned, "required", cJSON_IsTrue(member(crossings, "required"))) != NULL &&
                runtime_add_owned(planned, "session", published_session(session, plan, crossings, wire));
    if (!built) {
        cJSON_Delete(planned);
        return NULL;
    }
    return planned;
}

/** Adds to plan what crossings, planned over wire, mean for the layer, unless it crosses into no other; 0 out of memory. */
static int add_planned(const runtime_session_place *place, const runtime_crossing_session *session, cJSON *plan,
                       const cJSON *crossings, const cJSON *wire) {
    return !crosses(crossings) ||
           runtime_add_owned(plan, "crossings", planned_crossings(place, session, plan, crossings, wire));
}

/** left_out with language as well, whose layer serves none; NULL, left_out then freed, when memory runs out. */
static cJSON *serving_none(cJSON *left_out, const char *language) {
    if (left_out != NULL && member(left_out, language) == NULL && cJSON_AddTrueToObject(left_out, language) == NULL) {
        cJSON_Delete(left_out);
        return NULL;
    }
    return left_out;
}

/** left_out with every layer an anchor can import nothing from: its own, and each that cannot start beside it. */
static cJSON *serving_none_beside_anchor(cJSON *left_out, const runtime_crossing_session *session) {
    cJSON *needing = runtime_layers_needing_inside(session->described, session->language);
    const cJSON *layer;
    left_out = serving_none(left_out, session->language);
    cJSON_ArrayForEach(layer, needing) {
        left_out = serving_none(left_out, layer->string);
    }
    if (needing == NULL) {
        cJSON_Delete(left_out);
        return NULL;
    }
    cJSON_Delete(needing);
    return left_out;
}

static int add_front_door_crossings(const runtime_session_place *place, const runtime_crossing_session *session,
                                    int anchors, cJSON *plan, const cJSON *found, cJSON **refusal) {
    runtime_crossing_session formed = *session;
    cJSON *left_out = runtime_left_out_layers(found);
    left_out = anchors ? serving_none_beside_anchor(left_out, session) : left_out;
    formed.left_out = left_out;
    cJSON *crossings = left_out == NULL ? NULL : runtime_plan_crossings(&formed, refusal);
    int settled = crossings != NULL && is_settled(place, &formed, plan, crossings, refusal);
    int exports = settled && cJSON_GetArraySize(member(crossings, "exporting")) > 0;
    cJSON *wire = exports ? made_wire(place, crossings, refusal) : NULL;
    int added = settled && (!exports || wire != NULL) && add_planned(place, &formed, plan, crossings, wire) &&
                (cJSON_GetArraySize(left_out) == 0 || cJSON_AddTrueToObject(plan, "replaceable") != NULL);
    cJSON_Delete(wire);
    cJSON_Delete(crossings);
    cJSON_Delete(left_out);
    return added;
}

/** 1 with *refusal set, marked to have the layer left out, when it needs a plugin inside the application. */
static int is_apart_from_front_door(const runtime_session_place *place, const runtime_crossing_session *session,
                                    cJSON **refusal) {
    if (!runtime_needs_plugin_inside(session->described, session->language, place->front_door, refusal)) {
        return 0;
    }
    if (*refusal != NULL && (cJSON_AddTrueToObject(*refusal, "waits") == NULL ||
                             cJSON_AddTrueToObject(*refusal, "stays") == NULL)) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
    }
    return 1;
}

/** Whether the layer could cross as its plugins ask, no matter which layers run; 0 as runtime_plan_crossings refuses. */
static int can_cross(const runtime_crossing_session *session, cJSON **refusal) {
    cJSON *crossings = runtime_plan_crossings(session, refusal);
    cJSON_Delete(crossings);
    return crossings != NULL;
}

static int add_later_crossings(const runtime_session_place *place, const runtime_crossing_session *session, cJSON *plan,
                               const cJSON *wire, cJSON **refusal) {
    runtime_crossing_session joined = *session;
    cJSON *left_out = can_cross(session, refusal) ? unreachable_layers(session, wire) : NULL;
    joined.left_out = left_out;
    cJSON *crossings = left_out == NULL ? NULL : runtime_plan_crossings(&joined, refusal);
    int waits = cJSON_GetArraySize(member(crossings, "exports")) > 0 &&
                runtime_layer_endpoint(wire, session->language) == NULL;
    if (waits) {
        *refusal = waiting_refusal(place, session);
    }
    int added = crossings != NULL && !waits && add_planned(place, &joined, plan, crossings, wire);
    cJSON_Delete(crossings);
    cJSON_Delete(left_out);
    return added;
}

const char *runtime_running_endpoint(const cJSON *wire, const char *language) {
    return runtime_repair_of(wire, language) == RUNTIME_REPAIR_NONE ? endpoint_of(wire, language) : NULL;
}

/** {<language>: <endpoint>} of every layer crossings imports from, the endpoint empty for one wire has not running. */
static cJSON *joined_layers(const cJSON *crossings, const cJSON *wire) {
    cJSON *joined = cJSON_CreateObject();
    const cJSON *import;
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        const char *language = runtime_json_text(import, "layer");
        const char *endpoint = runtime_running_endpoint(wire, language);
        if (joined != NULL && cJSON_AddStringToObject(joined, language, endpoint == NULL ? "" : endpoint) == NULL) {
            cJSON_Delete(joined);
            joined = NULL;
        }
    }
    return joined;
}

/** joined_layers of a front door inside its application were every layer to run; NULL as the planning answers. */
static cJSON *wanted_layers(const runtime_crossing_session *session, const cJSON *wire, cJSON **refusal) {
    runtime_crossing_session whole = *session;
    cJSON *inside = serving_none(cJSON_CreateObject(), session->language);
    whole.left_out = inside;
    cJSON *crossings = inside == NULL ? NULL : runtime_plan_crossings(&whole, refusal);
    cJSON *joined = crossings == NULL ? NULL : joined_layers(crossings, wire);
    cJSON_Delete(crossings);
    cJSON_Delete(inside);
    return joined;
}

/** {<language>: true} of language, whose layer serves none, and of each layer joined has not running. */
static cJSON *absent_layers(const cJSON *joined, const char *language) {
    cJSON *absent = serving_none(cJSON_CreateObject(), language);
    const cJSON *endpoint;
    cJSON_ArrayForEach(endpoint, joined) {
        absent = endpoint->valuestring[0] == 0 ? serving_none(absent, endpoint->string) : absent;
    }
    return absent;
}

/** Adds the imports of a front door inside its application from each layer wire has running, and `joined`. */
static int add_in_process_crossings(const runtime_session_place *place, const runtime_crossing_session *session,
                                    cJSON *plan, const cJSON *wire, cJSON **refusal) {
    runtime_crossing_session present = *session;
    cJSON *joined = wanted_layers(session, wire, refusal);
    cJSON *absent = joined == NULL ? NULL : absent_layers(joined, session->language);
    present.left_out = absent;
    cJSON *crossings = absent == NULL ? NULL : runtime_plan_crossings(&present, refusal);
    int added = crossings != NULL && add_planned(place, &present, plan, crossings, wire);
    cJSON_Delete(crossings);
    cJSON_Delete(absent);
    if (!added) {
        cJSON_Delete(joined);
        return 0;
    }
    return runtime_add_owned(plan, "joined", joined);
}

int runtime_add_session_crossings(const runtime_session_place *place, const runtime_crossing_session *session,
                                  runtime_session_part part, cJSON *plan, cJSON **refusal) {
    int out_of_memory = 0;
    int added = 0;
    cJSON *found = runtime_session_wire(place, &out_of_memory);
    if (!out_of_memory && part == RUNTIME_SESSION_IN_PROCESS) {
        added = add_in_process_crossings(place, session, plan, found, refusal);
    } else if (!out_of_memory && part == RUNTIME_SESSION_LAYER_BESIDE_ANCHOR) {
        added = !is_apart_from_front_door(place, session, refusal) &&
                add_later_crossings(place, session, plan, found, refusal);
    } else if (!out_of_memory && part == RUNTIME_SESSION_LATER_LAYER) {
        added = add_later_crossings(place, session, plan, found, refusal);
    } else if (!out_of_memory) {
        added = add_front_door_crossings(place, session, part == RUNTIME_SESSION_ANCHOR, plan, found, refusal);
    }
    cJSON_Delete(found);
    return added;
}
