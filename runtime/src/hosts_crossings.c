#include "hosts_crossings.h"
#include "allocation.h"

#include <string.h>

#include "boot_hint.h"
#include "cache_refusal.h"
#include "catalog_patterns.h"
#include "host_path.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"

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

static int provides(const cJSON *plugin, const char *capability) {
    return lists(cJSON_GetObjectItemCaseSensitive(plugin, "provides"), capability);
}

const cJSON *runtime_provider_elsewhere(const cJSON *described, const char *capability, const char *language) {
    const cJSON *plugin;
    const cJSON *elsewhere = NULL;
    cJSON_ArrayForEach(plugin, described) {
        if (runtime_json_text(plugin, "language") == NULL || !provides(plugin, capability)) {
            continue;
        }
        if (is_written_in(plugin, language)) {
            return NULL;
        }
        elsewhere = elsewhere == NULL ? plugin : elsewhere;
    }
    return elsewhere;
}

static const char *edge_text(const cJSON *edge, const char *member) {
    return runtime_json_text(edge, member);
}

static int is_edge(const cJSON *edge, const char *importer, const char *exporter, const char *capability) {
    return strcmp(edge_text(edge, "importer"), importer) == 0 && strcmp(edge_text(edge, "exporter"), exporter) == 0 &&
           strcmp(edge_text(edge, "capability"), capability) == 0;
}

static int has_edge(const cJSON *edges, const char *importer, const char *exporter, const char *capability) {
    const cJSON *edge;
    cJSON_ArrayForEach(edge, edges) {
        if (is_edge(edge, importer, exporter, capability)) {
            return 1;
        }
    }
    return 0;
}

/**
 * Adds {importer, exporter, capability, consumer, provider, required} unless edges holds that crossing, required true
 * when no plugin of the consumer's language provides the capability; 0 out of memory.
 */
static int add_edge(cJSON *edges, const cJSON *consumer, const char *capability, const cJSON *provider, int required) {
    const char *importer = runtime_json_text(consumer, "language");
    const char *exporter = runtime_json_text(provider, "language");
    if (has_edge(edges, importer, exporter, capability)) {
        return 1;
    }
    cJSON *edge = cJSON_CreateObject();
    int built = edge != NULL && cJSON_AddStringToObject(edge, "importer", importer) != NULL &&
                cJSON_AddStringToObject(edge, "exporter", exporter) != NULL &&
                cJSON_AddStringToObject(edge, "capability", capability) != NULL &&
                cJSON_AddStringToObject(edge, "consumer", consumer->string) != NULL &&
                cJSON_AddStringToObject(edge, "provider", provider->string) != NULL &&
                cJSON_AddBoolToObject(edge, "required", required) != NULL && cJSON_AddItemToArray(edges, edge);
    if (!built) {
        cJSON_Delete(edge);
    }
    return built;
}

/** Whether a plugin before plugin in described is written in plugin's language and provides capability. */
static int provided_before(const cJSON *described, const cJSON *plugin, const char *capability) {
    for (const cJSON *earlier = described->child; earlier != plugin; earlier = earlier->next) {
        if (is_written_in(earlier, runtime_json_text(plugin, "language")) && provides(earlier, capability)) {
            return 1;
        }
    }
    return 0;
}

/** Adds an edge into consumer from the first provider of capability in each other language; 0 out of memory. */
static int add_edges_of(cJSON *edges, const cJSON *described, const cJSON *consumer, const char *capability) {
    const char *language = runtime_json_text(consumer, "language");
    int required = runtime_provider_elsewhere(described, capability, language) != NULL;
    const cJSON *provider;
    cJSON_ArrayForEach(provider, described) {
        int other = runtime_json_text(provider, "language") != NULL && !is_written_in(provider, language) &&
                    provides(provider, capability) && !provided_before(described, provider, capability);
        if (other && !add_edge(edges, consumer, capability, provider, required)) {
            return 0;
        }
    }
    return 1;
}

/** Every crossing the session's plugins need, as add_edge records them; NULL when memory runs out. */
static cJSON *session_edges(const cJSON *described) {
    cJSON *edges = cJSON_CreateArray();
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        const char *language = runtime_json_text(plugin, "language");
        const cJSON *capability;
        cJSON_ArrayForEach(capability, cJSON_GetObjectItemCaseSensitive(plugin, "consumes")) {
            const char *name = cJSON_GetStringValue(capability);
            if (edges != NULL && language != NULL && name != NULL && !add_edges_of(edges, described, plugin, name)) {
                cJSON_Delete(edges);
                edges = NULL;
            }
        }
    }
    return edges;
}

/** The libraries the boot hint of language's layer names, by id, none when it has no hint; NULL out of memory. */
static cJSON *layer_libraries(const char *cache, const char *language) {
    char *layer_id = runtime_language_host_id(language);
    cJSON *refusal = NULL;
    cJSON *hint = layer_id == NULL ? NULL : runtime_layer_hint(cache, layer_id, &refusal);
    cJSON *libraries = cJSON_DetachItemFromObjectCaseSensitive(hint, "libraries");
    if (libraries == NULL && (hint != NULL || refusal != NULL)) {
        libraries = cJSON_CreateObject();
    }
    cJSON_Delete(refusal);
    cJSON_Delete(hint);
    spisor_memory_release(layer_id);
    return libraries;
}

/** 1 when the declaration beside library lists capability among its contracts, 0 when not, -1 out of memory. */
static int publishes(const cJSON *library, const char *capability) {
    const char *directory = runtime_json_text(library, "directory");
    char *path = directory == NULL ? NULL : runtime_joined(directory, RUNTIME_LIBRARY_DECLARATION);
    int out_of_memory = directory != NULL && path == NULL;
    cJSON *declaration = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    const cJSON *contract;
    int published = 0;
    cJSON_ArrayForEach(contract, cJSON_GetObjectItemCaseSensitive(declaration, "contracts")) {
        const char *named = runtime_json_text(contract, "capability");
        published = published || (named != NULL && strcmp(named, capability) == 0);
    }
    cJSON_Delete(declaration);
    spisor_memory_release(path);
    return out_of_memory ? -1 : published;
}

/** 1 when both of a library's copies publish capability's contract, 0 when either does not, -1 out of memory. */
static int both_publish(const cJSON *library, const cJSON *beside, const char *capability) {
    int imported = beside == NULL ? 0 : publishes(library, capability);
    int exported = imported != 1 ? imported : publishes(beside, capability);
    return exported;
}

/** 1 when a library both layers of edge load publishes its capability's contract; 0 otherwise, -1 out of memory. */
static int has_shared_contract(const char *cache, const cJSON *edge) {
    cJSON *imported = layer_libraries(cache, edge_text(edge, "importer"));
    cJSON *exported = imported == NULL ? NULL : layer_libraries(cache, edge_text(edge, "exporter"));
    const char *capability = edge_text(edge, "capability");
    const cJSON *library;
    int shared = exported == NULL ? -1 : 0;
    cJSON_ArrayForEach(library, (exported == NULL ? NULL : imported)) {
        if (shared == 0) {
            shared = both_publish(library, cJSON_GetObjectItemCaseSensitive(exported, library->string), capability);
        }
    }
    cJSON_Delete(exported);
    cJSON_Delete(imported);
    return shared;
}

/** Whether from reaches target following importer to exporter within budget steps. */
static int reaches(const cJSON *edges, const char *from, const char *target, int budget) {
    const cJSON *edge;
    if (budget <= 0) {
        return 0;
    }
    cJSON_ArrayForEach(edge, edges) {
        if (strcmp(edge_text(edge, "importer"), from) == 0 &&
            (strcmp(edge_text(edge, "exporter"), target) == 0 ||
             reaches(edges, edge_text(edge, "exporter"), target, budget - 1))) {
            return 1;
        }
    }
    return 0;
}

static cJSON *missing_contract_refusal(const cJSON *edge) {
    const char *capability = edge_text(edge, "capability");
    const char *parts[12] = {edge_text(edge, "consumer"),
                             " (",
                             edge_text(edge, "importer"),
                             ") consumes ",
                             capability,
                             ", which only ",
                             edge_text(edge, "provider"),
                             " (",
                             edge_text(edge, "exporter"),
                             ") provides, and no library both layers load publishes the contract of ",
                             capability,
                             ", so the call cannot cross between them"};
    const char *fix_parts[4] = {"load a library declaring ", capability,
                                " among its contracts in both layers, enable a provider written in the consumer's "
                                "language, or disable ",
                                edge_text(edge, "consumer")};
    char *fix = runtime_cache_text(fix_parts, 4);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 12, fix);
    spisor_memory_release(fix);
    return refusal;
}

static cJSON *cycle_refusal(const cJSON *edge) {
    const char *parts[7] = {"the ", edge_text(edge, "importer"), " layer imports ", edge_text(edge, "capability"),
                            " from the ", edge_text(edge, "exporter"),
                            " layer, which imports from it in turn, and layers importing from each other cannot "
                            "start, since each waits for the other to listen"};
    const char *fix_parts[2] = {"enable providers so the calls cross one way between the layers, or disable ",
                                edge_text(edge, "consumer")};
    char *fix = runtime_cache_text(fix_parts, 2);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 7, fix);
    spisor_memory_release(fix);
    return refusal;
}

cJSON *runtime_uncrossed_refusal(const char *consumer, const char *language, const char *capability,
                                 const cJSON *provider, int in_process) {
    const char *parts[10] = {consumer,
                             " (",
                             language,
                             ") consumes ",
                             capability,
                             ", which only ",
                             provider->string,
                             " (",
                             runtime_json_text(provider, "language"),
                             in_process ? ") provides, and an in-process start runs the front door's layer alone inside "
                                          "its application, with no other layer of the session started for it to "
                                          "import from"
                                        : ") provides, and a start that runs one layer alone carries no call between "
                                          "layers"};
    const char *fix_parts[5] = {"enable a provider of ", capability,
                                " written in the consumer's language, or disable ", consumer,
                                in_process ? ", or start the loader with spisor-host launch, whose layers cross" : ""};
    char *fix = runtime_cache_text(fix_parts, 5);
    cJSON *refusal = fix == NULL ? NULL : runtime_cache_refusal(parts, 10, fix);
    spisor_memory_release(fix);
    return refusal;
}

/** Adds text to strings unless it lists it; 0 out of memory. */
static int add_once(cJSON *strings, const char *text) {
    cJSON *item = lists(strings, text) ? NULL : cJSON_CreateString(text);
    if (item != NULL && !cJSON_AddItemToArray(strings, item)) {
        cJSON_Delete(item);
        return 0;
    }
    return lists(strings, text);
}

/** The import from exporter in imports, added when there is none; NULL out of memory. */
static cJSON *import_from(cJSON *imports, const char *exporter) {
    cJSON *import;
    cJSON_ArrayForEach(import, imports) {
        if (strcmp(runtime_json_text(import, "layer"), exporter) == 0) {
            return import;
        }
    }
    import = cJSON_CreateObject();
    int built = import != NULL && cJSON_AddStringToObject(import, "layer", exporter) != NULL &&
                cJSON_AddArrayToObject(import, "capabilities") != NULL && cJSON_AddItemToArray(imports, import);
    if (!built) {
        cJSON_Delete(import);
        return NULL;
    }
    return import;
}

/** Adds what edge, whose contract both layers publish, means for language's plan; 0 out of memory. */
static int add_crossing(cJSON *crossings, const cJSON *edge, const char *language) {
    const char *capability = edge_text(edge, "capability");
    cJSON *import = strcmp(edge_text(edge, "importer"), language) != 0
                        ? NULL
                        : import_from(cJSON_GetObjectItemCaseSensitive(crossings, "imports"),
                                      edge_text(edge, "exporter"));
    return add_once(cJSON_GetObjectItemCaseSensitive(crossings, "exporting"), edge_text(edge, "exporter")) &&
           (strcmp(edge_text(edge, "importer"), language) != 0 ||
            (import != NULL && add_once(cJSON_GetObjectItemCaseSensitive(import, "capabilities"), capability))) &&
           (strcmp(edge_text(edge, "exporter"), language) != 0 ||
            add_once(cJSON_GetObjectItemCaseSensitive(crossings, "exports"), capability));
}

static cJSON *empty_crossings(void) {
    cJSON *crossings = cJSON_CreateObject();
    if (crossings == NULL || cJSON_AddArrayToObject(crossings, "imports") == NULL ||
        cJSON_AddArrayToObject(crossings, "exports") == NULL || cJSON_AddArrayToObject(crossings, "exporting") == NULL) {
        cJSON_Delete(crossings);
        return NULL;
    }
    return crossings;
}

/**
 * The edges a library both layers load publishes the contract of; NULL with *refusal set when one into language that no
 * provider of its own language stands beside publishes none, or with it NULL when memory runs out.
 */
static cJSON *contracted_edges(const runtime_crossing_session *session, const cJSON *edges, cJSON **refusal) {
    cJSON *planned = cJSON_CreateArray();
    const cJSON *edge;
    cJSON_ArrayForEach(edge, edges) {
        int shared = planned == NULL ? -1 : has_shared_contract(session->cache, edge);
        int required = strcmp(edge_text(edge, "importer"), session->language) == 0 &&
                       cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(edge, "required"));
        if (shared == 0 && required) {
            *refusal = missing_contract_refusal(edge);
        }
        if (shared < 0 || (shared == 0 && required) ||
            (shared == 1 && !cJSON_AddItemToArray(planned, cJSON_Duplicate(edge, 1)))) {
            cJSON_Delete(planned);
            return NULL;
        }
    }
    return planned;
}

/** The first edge into language that leads, through the layers it imports from, back to language; NULL for none. */
static const cJSON *cycle_of(const cJSON *edges, const char *language) {
    const cJSON *edge;
    cJSON_ArrayForEach(edge, edges) {
        if (strcmp(edge_text(edge, "importer"), language) == 0 &&
            (strcmp(edge_text(edge, "exporter"), language) == 0 ||
             reaches(edges, edge_text(edge, "exporter"), language, cJSON_GetArraySize(edges)))) {
            return edge;
        }
    }
    return NULL;
}

static cJSON *crossings_of(const cJSON *planned, const char *language) {
    cJSON *crossings = empty_crossings();
    const cJSON *edge;
    cJSON_ArrayForEach(edge, (crossings == NULL ? NULL : planned)) {
        if (crossings != NULL && !add_crossing(crossings, edge, language)) {
            cJSON_Delete(crossings);
            crossings = NULL;
        }
    }
    return crossings;
}

cJSON *runtime_plan_crossings(const runtime_crossing_session *session, cJSON **refusal) {
    cJSON *edges = session_edges(session->described);
    cJSON *planned = NULL;
    const cJSON *cycle;
    cJSON *crossings = NULL;
    *refusal = NULL;
    planned = edges == NULL ? NULL : contracted_edges(session, edges, refusal);
    cycle = planned == NULL ? NULL : cycle_of(planned, session->language);
    if (cycle != NULL) {
        *refusal = cycle_refusal(cycle);
    } else if (planned != NULL) {
        crossings = crossings_of(planned, session->language);
    }
    cJSON_Delete(planned);
    cJSON_Delete(edges);
    return crossings;
}
