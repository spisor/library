#ifndef RUNTIME_HOSTS_CROSSINGS_H
#define RUNTIME_HOSTS_CROSSINGS_H

#include "cJSON.h"

/**
 * What a planner reads of one session: `described`, every plugin of the run by id as {language?, provides, consumes},
 * `language`, the layer being planned, `cache`, whose boot hints name the libraries each layer `<language>-host` loads,
 * and `left_out`, {<language>: true} of the layers the session goes on without, whose plugins then provide nothing to
 * another layer, NULL for none.
 */
typedef struct runtime_crossing_session {
    const cJSON *described;
    const char *language;
    const char *cache;
    const cJSON *left_out;
} runtime_crossing_session;

/**
 * The crossings of a SERVE session's layer: a capability a plugin of a layer consumes is a crossing into the consumer's
 * layer from every other layer a plugin of whose language provides it, whether or not one of the consumer's own
 * language does, so a consumer of many implementations sees each, planned only when a library both layers load
 * publishes the capability's contract in its declaration's `contracts`. A crossing whose consumer has a provider of its
 * own language is dropped where it would make layers import from each other, since each would wait for the other.
 *
 * @return {imports: [{layer, capabilities, required}], exports: [capability], importers: [language], exporting:
 * {<language>: {<capability>: true}}, required}: the layers language imports from with what it takes of each, required
 * those its consumers have no other provider of; what it serves to others, which is only ever what its own plugins
 * provide, and to whom; every layer of the session that exports with what it serves; and whether a consumer on either
 * side of one of language's crossings has no other provider. NULL with *refusal set when a plugin of language consumes
 * a capability only another layer provides and no library both layers load publishes its contract, or when language
 * must import, directly or through other layers, from a layer that must import from it, or with it NULL when memory
 * runs out.
 */
cJSON *runtime_plan_crossings(const runtime_crossing_session *session, cJSON **refusal);

/**
 * What language's layer runs in a session, {host, libraries: {<id>: <version>}, plugins: {<id>: <version>}, exports:
 * {<capability>: true}}: the version of its host and of every library as its boot hint names them now, its plugins among
 * versions, and exports; NULL when memory runs out. Two runs of one layer are alike when these are.
 */
cJSON *runtime_layer_run(const runtime_crossing_session *session, const char *language, const cJSON *versions,
                         const cJSON *exports);

/**
 * The refusal of a start that cannot cross, an ACTION, a non-session or an in-process one, in_process 1 for the last:
 * consumer, written in language, consumes capability, which only provider, of another language, provides; NULL when
 * memory runs out.
 *
 * @implNote An in-process start imports from the layers of a session spisor-host formed, whose wire record
 * (session_wire.h) it reads; without that record there is none.
 */
cJSON *runtime_uncrossed_refusal(const char *consumer, const char *language, const char *capability,
                                 const cJSON *provider, int in_process);

/**
 * 1 with *refusal set, or NULL when memory runs out, when a plugin written in language consumes a capability that only
 * a plugin written in inside provides, whose layer runs inside its application, where no other can import from it; 0
 * otherwise.
 */
int runtime_needs_plugin_inside(const cJSON *described, const char *language, const char *inside, cJSON **refusal);

/** {<language>: true} of each layer runtime_needs_plugin_inside finds one for; NULL when memory runs out. */
cJSON *runtime_layers_needing_inside(const cJSON *described, const char *inside);

/**
 * The first plugin of described other than in language that provides capability, consumed by a plugin of language
 * when no plugin of language provides it; NULL when a plugin of language does, or none of another language does.
 */
const cJSON *runtime_provider_elsewhere(const cJSON *described, const char *capability, const char *language);

#endif
