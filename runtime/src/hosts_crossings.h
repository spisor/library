#ifndef RUNTIME_HOSTS_CROSSINGS_H
#define RUNTIME_HOSTS_CROSSINGS_H

#include "cJSON.h"

/**
 * What a planner reads of one session: `described`, every plugin of the run by id as {language?, provides, consumes},
 * `language`, the layer being planned, and `cache`, whose boot hints name the libraries each layer `<language>-host`
 * loads.
 */
typedef struct runtime_crossing_session {
    const cJSON *described;
    const char *language;
    const char *cache;
} runtime_crossing_session;

/**
 * The crossings of a SERVE session's layer: a capability a plugin of a layer consumes is a crossing into the consumer's
 * layer from every other layer a plugin of whose language provides it, whether or not one of the consumer's own
 * language does, so a consumer of many implementations sees each, planned only when a library both layers load
 * publishes the capability's contract in its declaration's `contracts`.
 *
 * @return {imports: [{layer, capabilities}], exports: [capability], exporting: [language]}: the layers language
 * imports from with what it takes of each, what it serves to others, which is only ever what its own plugins provide,
 * and every language of the session that exports, each once in the order first met; NULL with *refusal set when a
 * plugin of language consumes a capability only another layer provides and no library both layers load publishes its
 * contract, or when language imports, directly or through other layers, from a layer that imports from it, or with
 * it NULL when memory runs out.
 */
cJSON *runtime_plan_crossings(const runtime_crossing_session *session, cJSON **refusal);

/**
 * The refusal of a start that cannot cross, an ACTION, a non-session or an in-process one, in_process 1 for the last:
 * consumer, written in language, consumes capability, which only provider, of another language, provides; NULL when
 * memory runs out.
 *
 * @implNote An in-process start runs inside its application with no launch beside it, so no layer of the session is
 * started for it to import from; the session's wire record (session_wire.h) is what such an import would read.
 */
cJSON *runtime_uncrossed_refusal(const char *consumer, const char *language, const char *capability,
                                 const cJSON *provider, int in_process);

/**
 * The first plugin of described other than in language that provides capability, consumed by a plugin of language
 * when no plugin of language provides it; NULL when a plugin of language does, or none of another language does.
 */
const cJSON *runtime_provider_elsewhere(const cJSON *described, const char *capability, const char *language);

#endif
