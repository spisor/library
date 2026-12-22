#ifndef HOST_SESSION_VARIABLES_H
#define HOST_SESSION_VARIABLES_H

#include "cJSON.h"
#include "front_door_window.h"

/**
 * What a launch knows of its session: the ids of every model that can answer it (runtime_front_door_models,
 * host_add_unmapped_tiers), their sizes, the front door's `base_url`, NULL for none, whether a provider serves the
 * session, and the loader's settings.
 */
typedef struct session_facts {
    const cJSON *mapped;
    runtime_model_sizes sizes;
    const char *base_url;
    int has_provider;
    const cJSON *settings;
} session_facts;

/**
 * Sets *has_provider to whether one of `plugins`, {id: version}, declares in its installed manifest that it provides
 * the capability the standard names as `application.proxy.providerCapability`; 0 when memory runs out.
 */
int host_session_has_provider(const char *cache, const cJSON *plugins, const cJSON *standard, int *has_provider);

/**
 * Adds to `environment`, which the application of `standard` is about to start with, the variables its proxy declares
 * for such a session, each only when the environment holds none of its name, so the user's own always stands:
 *
 * - with a model mapped, those of `modelVariables.beside` as they stand, and, when a provider serves the session, the
 *   smallest window of the mapped models under `modelVariables.window` (runtime_smallest_window). A window under its
 *   `output.below`, the user's own included, also gets `output.variable`: the `output.share` of it, never over the
 *   model's own output limit nor `output.most`. A model whose window is under `usableFrom` is named in `warnings`;
 * - when a provider serves the session, those of `sessionVariables.variables`, unless the loader's setting
 *   `variables.<name>` is false, or is not set and `sessionVariables.default` is false.
 *
 * A session with neither gets nothing. A line for the user goes into `warnings`; 0 when memory runs out.
 */
int host_add_session_variables(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings);

#endif
