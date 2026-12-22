#ifndef HOST_SESSION_TIERS_H
#define HOST_SESSION_TIERS_H

#include "cJSON.h"

/**
 * Sets in `environment` the variables of each tier the proxy's `modelVariables.tiers` names that neither the user's map
 * nor the user's own environment gave a model, to the model the front door at base_url answers that tier with, and adds
 * its id to `mapped`. A tier nothing answers, and one a model of the application's own answers, whose id begins with
 * `ownModels`, is left to the application; 0 when memory runs out.
 *
 * @implNote An application keeps the sizes of its own models for a name it knows, whatever answers it, so a tier left
 * out of the map would run with those while a smaller model answers.
 */
int host_add_unmapped_tiers(cJSON *environment, const cJSON *standard, const char *base_url, cJSON *mapped);

#endif
