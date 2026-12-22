#ifndef RUNTIME_FRONT_DOOR_MODELS_H
#define RUNTIME_FRONT_DOOR_MODELS_H

#include "cJSON.h"

/** The places a launch reads a front door's model map from: the cache, the state, the portable place and the loader's home. */
typedef struct runtime_front_door_places {
    const char *cache;
    const char *state;
    const char *portable;
    const char *loader_home;
} runtime_front_door_places;

/** name_template with every {{TIER}} replaced by tier in upper case, freed; NULL when memory runs out. */
char *runtime_tier_variable(const char *name_template, const char *tier);

/**
 * Sets in `models` the model variables the standard of loader_id names in `application.proxy.modelVariables`,
 * every `{{TIER}}` in `tierModel` and `tierModelName` standing for a tier in upper case, from the stored model map
 * (spisor/model_map.h) in the setting its front door, the standard's first required plugin at the version a live run
 * of loader_id runs, declares as `frontDoor.modelMap`, `setting:<key>`, merged from the loader's home over the
 * portable place over the plugin's defaults. Each tier's primary entry hands its model and, as the name, its stored
 * `name`, else the model id; the `default` slot's primary hands its model under `model`. A setting holding nothing
 * hands nothing. The model id of every entry of every chain, a fallback's included, goes into the array `mapped`,
 * each once, unless a fault below keeps it from being sent.
 *
 * A fault in the map never stops the application starting: a map that is no object, a tier that is not letters,
 * digits and _ alone, a chain of any other shape, a model or name with a control character or a space at either end,
 * and a tier whose variable an earlier tier of the map already set are each skipped with one line added to `warnings`.
 *
 * @implNote It runs at each launch rather than in the front door's run: one run serves every launch holding it, so a
 * map the user edits while it serves reaches the next launch. A stored model the catalog no longer holds is handed as
 * stored, since only the plugin reads catalogs, and the proxy's resolve then decides what serves it.
 *
 * @return 1; 0 with *refusal set to {message, fix} when the standard names model variables and its front door cannot
 * be found running, has a manifest that cannot be read, or declares no `frontDoor.modelMap`, or with it NULL when
 * memory runs out.
 */
int runtime_front_door_models(const runtime_front_door_places *places, const char *loader_id, const cJSON *standard,
                              cJSON *models, cJSON *mapped, cJSON *warnings, cJSON **refusal);

#endif
