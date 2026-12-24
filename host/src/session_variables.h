#ifndef HOST_SESSION_VARIABLES_H
#define HOST_SESSION_VARIABLES_H

#include "cJSON.h"
#include "front_door_window.h"
#include "session_tiers.h"

/**
 * What a launch knows of its session: the models that can answer it, whose smallest sets its limits, where the user maps
 * others, NULL when that is unknown, their sizes, the front door's `base_url`, NULL for none, whether a provider serves the
 * session, the loader's settings, and whether the application is handed the front door's placeholder, having no login of
 * its own (host_is_handed_placeholder).
 */
typedef struct session_facts {
    const session_models *models;
    const char *map_setting;
    runtime_model_sizes sizes;
    const char *base_url;
    int has_provider;
    const cJSON *settings;
    int is_handed_placeholder;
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
 *   model's own output limit nor `output.most`, unless a slot of the map holds the application's own login. A model whose window is under `usableFrom` is named in `warnings`, as is
 *   one the user did not map whose window is smaller than what else answers the session, with where to choose;
 * - when a provider serves the session, those of `sessionVariables.variables`, unless the loader's setting
 *   `variables.<name>` is false, or is not set and `sessionVariables.default` is false, or is not set and
 *   `sessionVariables.onlyWithPlaceholder` names it while the application has a login of its own.
 *
 * A session with neither gets nothing. A line for the user goes into `warnings`; 0 when memory runs out.
 */
int host_add_session_variables(cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings);

/** The count of tokens environment holds under name, in thousands with a k and in millions with an m; 0 for no such count. */
double host_token_count(const cJSON *environment, const char *name);

#endif
