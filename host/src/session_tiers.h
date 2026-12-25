#ifndef HOST_SESSION_TIERS_H
#define HOST_SESSION_TIERS_H

#include "cJSON.h"
#include "front_door_window.h"

/**
 * The models that can answer a session: their ids, the mapped model standing in for a smaller one, NULL when the user
 * mapped nothing, and whether the application's own models answer some tier.
 *
 * `awaited` names the providers that may still join the session, NULL for none. What answers a tier now need not answer
 * it then, so where nothing is mapped each such tier is left `is_open`: handed under its own name, which the front door
 * decides at every request, while the application, knowing no such model, keeps to the session's window. Where something
 * is mapped, tiers `are_settled` for the whole run, since only what the user mapped may limit it and a model that joins
 * later may be smaller. `assumes` is whether nothing is known of what the awaited ones offer.
 *
 * `own_login` holds {slot: the ids of the models beside it} for each slot of the map that holds the application's own login,
 * NULL for none. That login
 * answers only the names the application itself asks for, so a tier that may reach it is never handed another.
 *
 * `fallback_slot` is the slot of the user's map the fallback is the first model of, NULL when no slot hands it.
 */
typedef struct session_models {
    cJSON *ids;
    const char *fallback;
    int has_own;
    const char *awaited;
    int is_open;
    int are_settled;
    int assumes;
    const cJSON *own_login;
    const char *fallback_slot;
} session_models;

/**
 * Sets in `environment` the variables of each tier the proxy's `modelVariables.tiers` names that neither the user's map
 * nor the user's own environment gave a model: to the tier's own name, which the front door answers with what the map holds
 * at each request, and to show the model the front door at base_url answers it with now. While a provider is awaited it is
 * the model itself, since what answers the name then may be smaller than the session's limits. A tier
 * nothing answers, and one a model of the application's own answers, whose id begins with `ownModels`, is left to the
 * application; 0 when memory runs out.
 *
 * With a `fallback`, `environment` holds the session's limits already, and `ids` stays as the user mapped it: a model
 * the user did not map is handed only when its own window and output limit are known to reach those limits, the window
 * variable and the reply limit, or, where none is set, the smallest output limit a mapped model states. Otherwise the
 * fallback is, by the name of its slot. Without one, each model handed is added to `ids`, whose smallest sets the limits then.
 *
 * With base_url NULL the front door is not asked, as while no provider it could answer for is there: it would pass the
 * question on to where the application talks to without it.
 *
 * @implNote An application keeps the sizes of its own models for a name it knows, whatever answers it, so a tier left
 * out of the map would run with those while a smaller model answers.
 */
int host_add_unmapped_tiers(cJSON *environment, const cJSON *standard, const char *base_url,
                            const runtime_model_sizes *sizes, session_models *models);

#endif
