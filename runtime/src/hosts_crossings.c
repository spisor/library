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

static cJSON *inside_refusal(const cJSON *consumer, const char *capability, const cJSON *provider) {
    const char *language = runtime_json_text(provider, "language");
    const char *parts[10] = {consumer->string,
                             " (",
                             runtime_json_text(consumer, "language"),
                             ") consumes ",
                             capability,
                             ", which only ",
                             provider->string,
                             " (",
                             language,
                             ") provides, and that runs inside the application, where no other layer can import from "
                             "it"};
    const char *fix_parts[5] = {"enable a provider of ", capability, " written in another language than ", language,
                                ", or disable "};
    char *fix = runtime_cache_text(fix_parts, 5);
    const char *whole_parts[2] = {fix, consumer->string};
    char *whole = fix == NULL ? NULL : runtime_cache_text(whole_parts, 2);
    cJSON *refusal = whole == NULL ? NULL : runtime_cache_refusal(parts, 10, whole);
    spisor_memory_release(whole);
    spisor_memory_release(fix);
    return refusal;
}

/** The provider of capability written in language when nothing written in another provides it; NULL otherwise. */
static const cJSON *only_provider_in(const cJSON *described, const char *capability, const char *language) {
    const cJSON *plugin;
    const cJSON *only = NULL;
    cJSON_ArrayForEach(plugin, described) {
        if (runtime_json_text(plugin, "language") == NULL || !provides(plugin, capability)) {
            continue;
        }
        if (!is_written_in(plugin, language)) {
            return NULL;
        }
        only = only == NULL ? plugin : only;
    }
    return only;
}

/** Whether consumer needs a plugin written in inside, *capability and *provider then what it needs of which. */
static int needs_inside(const cJSON *described, const cJSON *consumer, const char *inside, const char **capability,
                        const cJSON **provider) {
    const cJSON *consumed;
    if (runtime_json_text(consumer, "language") == NULL || is_written_in(consumer, inside)) {
        return 0;
    }
    cJSON_ArrayForEach(consumed, cJSON_GetObjectItemCaseSensitive(consumer, "consumes")) {
        *capability = cJSON_GetStringValue(consumed);
        *provider = *capability == NULL ? NULL : only_provider_in(described, *capability, inside);
        if (*provider != NULL) {
            return 1;
        }
    }
    return 0;
}

int runtime_needs_plugin_inside(const cJSON *described, const char *language, const char *inside, cJSON **refusal) {
    const cJSON *consumer;
    cJSON_ArrayForEach(consumer, described) {
        const char *capability = NULL;
        const cJSON *provider = NULL;
        if (is_written_in(consumer, language) && needs_inside(described, consumer, inside, &capability, &provider)) {
            *refusal = inside_refusal(consumer, capability, provider);
            return 1;
        }
    }
    return 0;
}

cJSON *runtime_layers_needing_inside(const cJSON *described, const char *inside) {
    cJSON *layers = cJSON_CreateObject();
    const cJSON *consumer;
    cJSON_ArrayForEach(consumer, described) {
        const char *language = runtime_json_text(consumer, "language");
        const char *capability = NULL;
        const cJSON *provider = NULL;
        if (layers != NULL && needs_inside(described, consumer, inside, &capability, &provider) &&
            cJSON_GetObjectItemCaseSensitive(layers, language) == NULL &&
            cJSON_AddTrueToObject(layers, language) == NULL) {
            cJSON_Delete(layers);
            layers = NULL;
        }
    }
    return layers;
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

/**
 * Adds an edge into consumer from the first provider of capability in each other language the session has a layer of; 0
 * out of memory.
 */
static int add_edges_of(cJSON *edges, const runtime_crossing_session *session, const cJSON *consumer,
                        const char *capability) {
    const cJSON *described = session->described;
    const char *language = runtime_json_text(consumer, "language");
    int required = runtime_provider_elsewhere(described, capability, language) != NULL;
    const cJSON *provider;
    cJSON_ArrayForEach(provider, described) {
        const char *written = runtime_json_text(provider, "language");
        int other = written != NULL && !is_written_in(provider, language) &&
                    cJSON_GetObjectItemCaseSensitive(session->left_out, written) == NULL &&
                    provides(provider, capability) && !provided_before(described, provider, capability);
        if (other && !add_edge(edges, consumer, capability, provider, required)) {
            return 0;
        }
    }
    return 1;
}

/** Every crossing the session's plugins need, as add_edge records them; NULL when memory runs out. */
static cJSON *session_edges(const runtime_crossing_session *session) {
    cJSON *edges = cJSON_CreateArray();
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, session->described) {
        const char *language = runtime_json_text(plugin, "language");
        const cJSON *capability;
        cJSON_ArrayForEach(capability, cJSON_GetObjectItemCaseSensitive(plugin, "consumes")) {
            const char *name = cJSON_GetStringValue(capability);
            if (edges != NULL && language != NULL && name != NULL && !add_edges_of(edges, session, plugin, name)) {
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

/**
 * 1 when the declaration beside library lists capability among its contracts, 0 when not or when the library names no
 * binary, so that no layer loads it, -1 out of memory.
 */
static int publishes(const cJSON *library, const char *capability) {
    const char *directory =
        runtime_json_text(library, "binary") == NULL ? NULL : runtime_json_text(library, "directory");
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
                             in_process ? ") provides, and no session of the loader's layers runs for the front door "
                                          "inside its application to import from"
                                        : ") provides, and a start that runs one layer alone carries no call between "
                                          "layers"};
    const char *fix_parts[5] = {"enable a provider of ", capability,
                                " written in the consumer's language, or disable ", consumer,
                                in_process ? ", or start the application again, whose entry forms the session" : ""};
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
                cJSON_AddArrayToObject(import, "capabilities") != NULL &&
                cJSON_AddArrayToObject(import, "required") != NULL && cJSON_AddItemToArray(imports, import);
    if (!built) {
        cJSON_Delete(import);
        return NULL;
    }
    return import;
}

static int is_required(const cJSON *edge) {
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(edge, "required"));
}

/** Adds capability to those exporting names for language; 0 out of memory. */
static int add_exporting(cJSON *exporting, const char *language, const char *capability) {
    cJSON *served = cJSON_GetObjectItemCaseSensitive(exporting, language);
    served = served == NULL ? cJSON_AddObjectToObject(exporting, language) : served;
    return served != NULL &&
           (cJSON_HasObjectItem(served, capability) || cJSON_AddTrueToObject(served, capability) != NULL);
}

static int add_import(cJSON *crossings, const cJSON *edge) {
    const char *capability = edge_text(edge, "capability");
    cJSON *import = import_from(cJSON_GetObjectItemCaseSensitive(crossings, "imports"), edge_text(edge, "exporter"));
    return import != NULL && add_once(cJSON_GetObjectItemCaseSensitive(import, "capabilities"), capability) &&
           (!is_required(edge) || add_once(cJSON_GetObjectItemCaseSensitive(import, "required"), capability));
}

static int add_export(cJSON *crossings, const cJSON *edge) {
    return add_once(cJSON_GetObjectItemCaseSensitive(crossings, "exports"), edge_text(edge, "capability")) &&
           add_once(cJSON_GetObjectItemCaseSensitive(crossings, "importers"), edge_text(edge, "importer"));
}

/** Adds what edge, whose contract both layers publish, means for language's plan; 0 out of memory. */
static int add_crossing(cJSON *crossings, const cJSON *edge, const char *language) {
    int imports = strcmp(edge_text(edge, "importer"), language) == 0;
    int exports = strcmp(edge_text(edge, "exporter"), language) == 0;
    if ((imports || exports) && is_required(edge)) {
        cJSON_SetBoolValue(cJSON_GetObjectItemCaseSensitive(crossings, "required"), 1);
    }
    return add_exporting(cJSON_GetObjectItemCaseSensitive(crossings, "exporting"), edge_text(edge, "exporter"),
                         edge_text(edge, "capability")) &&
           (!imports || add_import(crossings, edge)) && (!exports || add_export(crossings, edge));
}

static cJSON *empty_crossings(void) {
    cJSON *crossings = cJSON_CreateObject();
    if (crossings == NULL || cJSON_AddArrayToObject(crossings, "imports") == NULL ||
        cJSON_AddArrayToObject(crossings, "exports") == NULL || cJSON_AddArrayToObject(crossings, "importers") == NULL ||
        cJSON_AddObjectToObject(crossings, "exporting") == NULL ||
        cJSON_AddFalseToObject(crossings, "required") == NULL) {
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
        int required = strcmp(edge_text(edge, "importer"), session->language) == 0 && is_required(edge);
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

/** Which edges a search follows: every one, or only those a consumer cannot do without. */
typedef enum followed_edges { EVERY_EDGE, REQUIRED_EDGES } followed_edges;

/** Whether edge leaves from, or a layer one of the edges marked reached imports from. */
static int continues(const cJSON *edges, const char *reached, const cJSON *edge, const char *from) {
    const char *importer = edge_text(edge, "importer");
    const cJSON *earlier;
    size_t at = 0;
    cJSON_ArrayForEach(earlier, edges) {
        if (reached[at++] && strcmp(edge_text(earlier, "exporter"), importer) == 0) {
            return 1;
        }
    }
    return strcmp(importer, from) == 0;
}

/** Marks every followed edge that continues one marked before it: 1 when it marked any, 2 when one reaches target. */
static int marks_more(const cJSON *edges, char *reached, const char *from, const char *target, followed_edges followed) {
    const cJSON *edge;
    size_t at = 0;
    int marked = 0;
    cJSON_ArrayForEach(edge, edges) {
        if (!reached[at] && (followed == EVERY_EDGE || is_required(edge)) && continues(edges, reached, edge, from)) {
            reached[at] = 1;
            marked = 1;
            if (strcmp(edge_text(edge, "exporter"), target) == 0) {
                return 2;
            }
        }
        at++;
    }
    return marked;
}

/**
 * 1 when edge's exporter imports, directly or through others, from its importer, following the edges asked for; 0 when
 * it does not, -1 when memory runs out.
 *
 * @implNote Each edge is marked once, so a session whose layers import many capabilities of each other is searched as
 * fast as one importing few.
 */
static int closes_a_cycle(const cJSON *edges, const cJSON *edge, followed_edges followed) {
    char *reached = spisor_memory_allocate_zeroed((size_t)cJSON_GetArraySize(edges) + 1, 1);
    int found = reached == NULL ? -1 : 1;
    while (found == 1) {
        found = marks_more(edges, reached, edge_text(edge, "exporter"), edge_text(edge, "importer"), followed);
    }
    spisor_memory_release(reached);
    return found == 2 ? 1 : found;
}

/** Whether a required edge joins the same two layers as edge, so that dropping edge would part nothing. */
static int stands_beside_required(const cJSON *edges, const cJSON *edge) {
    const cJSON *other;
    cJSON_ArrayForEach(other, edges) {
        if (is_required(other) && strcmp(edge_text(other, "importer"), edge_text(edge, "importer")) == 0 &&
            strcmp(edge_text(other, "exporter"), edge_text(edge, "exporter")) == 0) {
            return 1;
        }
    }
    return 0;
}

static void drop_marked(cJSON *edges) {
    cJSON *edge = edges->child;
    while (edge != NULL) {
        cJSON *next = edge->next;
        if (cJSON_HasObjectItem(edge, "dropped")) {
            cJSON_Delete(cJSON_DetachItemViaPointer(edges, edge));
        }
        edge = next;
    }
}

/** Drops every edge a consumer can do without that closes a cycle over the followed edges; 0 out of memory. */
static int drop_closing(cJSON *edges, followed_edges followed) {
    cJSON *edge;
    cJSON_ArrayForEach(edge, edges) {
        int closes = is_required(edge) || stands_beside_required(edges, edge) ? 0 : closes_a_cycle(edges, edge, followed);
        if (closes < 0 || (closes && cJSON_AddTrueToObject(edge, "dropped") == NULL)) {
            return 0;
        }
    }
    drop_marked(edges);
    return 1;
}

/**
 * Drops the edges that make layers wait for each other though each consumer has a provider of its own language; 0 when
 * memory runs out.
 *
 * @implNote Each pass judges every edge against the same edges before it drops any, so every layer of the session drops
 * the same ones whatever order its plugins come in. The first keeps what a cycle of required edges alone does not
 * forbid, the second ends the cycles of optional ones left.
 */
static int drop_optional_cycles(cJSON *edges) {
    return drop_closing(edges, REQUIRED_EDGES) && drop_closing(edges, EVERY_EDGE);
}

/**
 * Sets *cycle to the first required edge into language that leads, through the layers it imports from, back to language,
 * NULL for none; 0 when memory runs out.
 */
static int cycle_of(const cJSON *edges, const char *language, const cJSON **cycle) {
    const cJSON *edge;
    *cycle = NULL;
    cJSON_ArrayForEach(edge, edges) {
        int closes = strcmp(edge_text(edge, "importer"), language) == 0 && is_required(edge)
                         ? closes_a_cycle(edges, edge, EVERY_EDGE)
                         : 0;
        if (closes != 0) {
            *cycle = closes < 0 ? NULL : edge;
            return closes > 0;
        }
    }
    return 1;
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
    cJSON *edges = session_edges(session);
    cJSON *planned = NULL;
    const cJSON *cycle = NULL;
    cJSON *crossings = NULL;
    *refusal = NULL;
    planned = edges == NULL ? NULL : contracted_edges(session, edges, refusal);
    int planning = planned != NULL && drop_optional_cycles(planned) && cycle_of(planned, session->language, &cycle);
    if (planning && cycle != NULL) {
        *refusal = cycle_refusal(cycle);
    } else if (planning) {
        crossings = crossings_of(planned, session->language);
    }
    cJSON_Delete(planned);
    cJSON_Delete(edges);
    return crossings;
}

/** {<id>: <version>} of every library hint names; NULL when memory runs out. */
static cJSON *library_versions(const cJSON *hint) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *library;
    cJSON_ArrayForEach(library, cJSON_GetObjectItemCaseSensitive(hint, "libraries")) {
        if (versions != NULL && !runtime_json_add_text(versions, library->string, runtime_json_text(library, "version"))) {
            cJSON_Delete(versions);
            versions = NULL;
        }
    }
    return versions;
}

static cJSON *plugin_versions(const cJSON *described, const char *language, const cJSON *versions) {
    cJSON *own = cJSON_CreateObject();
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, described) {
        if (own != NULL && is_written_in(plugin, language) &&
            !runtime_json_add_text(own, plugin->string, runtime_json_text(versions, plugin->string))) {
            cJSON_Delete(own);
            own = NULL;
        }
    }
    return own;
}

cJSON *runtime_layer_run(const runtime_crossing_session *session, const char *language, const cJSON *versions,
                         const cJSON *exports) {
    char *layer_id = runtime_language_host_id(language);
    cJSON *refusal = NULL;
    cJSON *hint = layer_id == NULL ? NULL : runtime_layer_hint(session->cache, layer_id, &refusal);
    cJSON *run = hint == NULL && refusal == NULL ? NULL : cJSON_CreateObject();
    int built = run != NULL && runtime_json_add_text(run, "host", runtime_json_text(hint, "host")) &&
                runtime_add_owned(run, "libraries", library_versions(hint)) &&
                runtime_add_owned(run, "plugins", plugin_versions(session->described, language, versions)) &&
                runtime_add_owned(run, "exports", exports == NULL ? cJSON_CreateObject() : cJSON_Duplicate(exports, 1));
    if (!built) {
        cJSON_Delete(run);
        run = NULL;
    }
    cJSON_Delete(refusal);
    cJSON_Delete(hint);
    spisor_memory_release(layer_id);
    return run;
}
