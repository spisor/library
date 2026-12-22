#ifndef HOST_SESSION_TIERS_H
#define HOST_SESSION_TIERS_H

#include "cJSON.h"
#include "front_door_window.h"

/**
 * The models that can answer a session: their ids, the mapped model standing in for a smaller one, NULL when the user
 * mapped nothing, and whether the application's own models answer some tier.
 */
typedef struct session_models {
    cJSON *ids;
    const char *fallback;
    int has_own;
} session_models;

/**
 * Sets in `environment` the variables of each tier the proxy's `modelVariables.tiers` names that neither the user's map
 * nor the user's own environment gave a model, to the model the front door at base_url answers that tier with. A tier
 * nothing answers, and one a model of the application's own answers, whose id begins with `ownModels`, is left to the
 * application; 0 when memory runs out.
 *
 * With a `fallback`, `environment` holds the session's limits already, and `ids` stays as the user mapped it: a model
 * the user did not map is handed only when its own window and output limit are known to reach those limits, the window
 * variable and the reply limit, or, where none is set, the smallest output limit a mapped model states. Otherwise the
 * fallback is handed. Without one, each model handed is added to `ids`, whose smallest sets the limits then.
 *
 * @implNote An application keeps the sizes of its own models for a name it knows, whatever answers it, so a tier left
 * out of the map would run with those while a smaller model answers.
 */
int host_add_unmapped_tiers(cJSON *environment, const cJSON *standard, const char *base_url,
                            const runtime_model_sizes *sizes, session_models *models);

#endif
