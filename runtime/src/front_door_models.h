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

/**
 * What a launch learns of the user's model map: every model id of it that can be sent, each once, {slot: the model its
 * first entry names} for each slot handed, where the map is kept, as the user is told it, freed, NULL when no map was
 * looked for, and {slot: the ids of the models beside it} for each slot that holds the application's own login, whose models
 * are never handed.
 * Made with runtime_mapped_models_init, ended with runtime_mapped_models_end.
 */
typedef struct runtime_mapped_models {
    cJSON *ids;
    cJSON *primaries;
    char *setting;
    cJSON *own_login;
} runtime_mapped_models;

/** 1, or 0 when memory runs out, *mapped to be ended either way. */
int runtime_mapped_models_init(runtime_mapped_models *mapped);

void runtime_mapped_models_end(runtime_mapped_models *mapped);

/**
 * The mapped model a request no slot was mapped for is meant for: the default slot's, else that of the first mapped one
 * of `tiers`, else of the first mapped slot of any name, borrowed; NULL when nothing is mapped.
 */
const char *runtime_fallback_model(const runtime_mapped_models *mapped, const cJSON *tiers);

/** The slot that model is the first of, borrowed; NULL when it is of a slot that hands nothing, or for no model. */
const char *runtime_fallback_slot(const runtime_mapped_models *mapped, const cJSON *tiers);

/** name_template with every {{TIER}} replaced by tier in upper case, freed; NULL when memory runs out. */
char *runtime_tier_variable(const char *name_template, const char *tier);

/**
 * Sets in `models` the model variables the standard of loader_id names in `application.proxy.modelVariables`,
 * every `{{TIER}}` in `tierModel` and `tierModelName` standing for a tier in upper case, from the stored model map
 * (spisor/model_map.h) in the setting the plugin front_door, NULL for none, at the version a live run of loader_id
 * runs, declares as `frontDoor.modelMap`, `setting:<key>`, merged from the loader's home over the
 * portable place over the plugin's defaults. Each tier with an entry is handed its own name, as the map
 * has it, and, to show, its primary's stored `name`, else the model id; the `default` slot is handed `default` under `model`.
 * A front door answers the name of a slot with what the map holds for it at that request, so a window that is open follows
 * a map changed since, which it could not by a model's id. A slot holding the application's
 * own login hands nothing, since that login answers only the names the application itself asks for. A setting holding
 * nothing hands nothing. *mapped, made by the caller, is filled, a fallback's model included, unless a fault below keeps it from
 * being sent.
 *
 * A fault in the map never stops the application starting: a map that is no object, a tier that is not letters,
 * digits and _ alone, a chain of any other shape, a model or name with a control character or a space at either end,
 * and a tier whose variable an earlier tier of the map already set are each skipped with one line added to `warnings`.
 *
 * @implNote It runs at each launch rather than in the front door's run: one run serves every launch holding it, so
 * what a launch shows is the map as the user left it. A stored model the catalog no longer holds is shown as stored, since only the plugin reads catalogs, and the proxy's resolve then decides what serves it.
 *
 * @return 1; 0 with *refusal set to {message, fix} when the standard names model variables and its front door cannot
 * be found running, has a manifest that cannot be read, or declares no `frontDoor.modelMap`, or with it NULL when
 * memory runs out.
 */
int runtime_front_door_models(const runtime_front_door_places *places, const char *loader_id, const char *front_door,
                              const cJSON *standard, cJSON *models, runtime_mapped_models *mapped, cJSON *warnings,
                              cJSON **refusal);

#endif
