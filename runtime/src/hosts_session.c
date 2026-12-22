#include "hosts_session.h"
#include "allocation.h"

#include <string.h>

#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"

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

/** The languages whose endpoint this start plans with, the front door's every exporting one; NULL out of memory. */
static cJSON *named_languages(const char *language, const cJSON *crossings, int front) {
    cJSON *languages = cJSON_CreateArray();
    int built = languages != NULL && (front || cJSON_GetArraySize(member(crossings, "exports")) == 0 ||
                                      add_text(languages, language));
    const cJSON *each;
    cJSON_ArrayForEach(each, (front ? member(crossings, "exporting") : member(crossings, "imports"))) {
        built = built && add_text(languages, front ? each->string : runtime_json_text(each, "layer"));
    }
    if (!built) {
        cJSON_Delete(languages);
        return NULL;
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

/** The session's wire record naming every endpoint this start plans with; NULL with *refusal set or out of memory. */
static cJSON *session_wire(const runtime_session_place *place, const runtime_crossing_session *session, int front,
                           const cJSON *crossings, cJSON **refusal) {
    cJSON *languages = named_languages(session->language, crossings, front);
    cJSON *wire = languages == NULL ? NULL
                  : front           ? runtime_make_session_wire(place, languages, refusal)
                                    : runtime_read_session_wire(place, languages, refusal);
    cJSON_Delete(languages);
    return wire;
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
                               add_item(exports, planned_export(capabilities, endpoint_of(wire, language))));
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

/** What the layer publishes of itself, as session_layers.h reads it; NULL when memory runs out. */
static cJSON *published_session(const runtime_crossing_session *session, const cJSON *plan, const cJSON *crossings,
                                const cJSON *wire) {
    const char *language = session->language;
    const cJSON *exports = member(member(crossings, "exporting"), language);
    cJSON *published = cJSON_CreateObject();
    cJSON *imports = published == NULL ? NULL : cJSON_AddArrayToObject(published, "imports");
    const cJSON *import;
    int built = imports != NULL &&
                (exports == NULL || cJSON_AddStringToObject(published, "listens", endpoint_of(wire, language)) != NULL) &&
                runtime_add_owned(published, "run",
                                  runtime_layer_run(session, language, member(plan, "plugins"), exports));
    cJSON_ArrayForEach(import, member(crossings, "imports")) {
        built = built && add_text(imports, endpoint_of(wire, runtime_json_text(import, "layer")));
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

int runtime_add_session_crossings(const runtime_session_place *place, const runtime_crossing_session *session, int front,
                                  cJSON *plan, cJSON **refusal) {
    cJSON *crossings = runtime_plan_crossings(session, refusal);
    int settled = crossings != NULL && (!front || is_settled(place, session, plan, crossings, refusal));
    int needs_wire = settled && (crosses(crossings) ||
                                 (front && cJSON_GetArraySize(member(crossings, "exporting")) > 0));
    cJSON *wire = needs_wire ? session_wire(place, session, front, crossings, refusal) : NULL;
    int added = settled && (!needs_wire || wire != NULL);
    if (added && crosses(crossings)) {
        added = runtime_add_owned(plan, "crossings", planned_crossings(place, session, plan, crossings, wire));
    }
    cJSON_Delete(wire);
    cJSON_Delete(crossings);
    return added;
}
