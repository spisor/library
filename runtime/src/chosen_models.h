#ifndef RUNTIME_CHOSEN_MODELS_H
#define RUNTIME_CHOSEN_MODELS_H

#include "cJSON.h"
#include "config.h"

/** What is said, as a clause, while the models the user chose are gone: that they are, and the two ways on. */
#define RUNTIME_MODELS_MISSING \
    "the models you chose are missing from your settings, so choose them again or start with your own login"

/** The setting a front door's manifest names as holding its model map, NULL when it names none. */
const char *runtime_model_map_setting(const cJSON *manifest);

/** Whether the stored `map` holds a target for any slot; one of another shape is no missing choice, so it counts as one. */
int runtime_is_any_model_chosen(const cJSON *map);

/**
 * Whether `map`, as the settings of `request`'s plugin hold it, lacks what the user chose: it holds no target, and the note
 * `plugins.<plugin>.modelsChosen` in the ecosystem settings of the request's home stands. *out_of_memory says when it cannot
 * be told.
 *
 * @implNote The note lies beside the switch of the plugin, in another file than the choice itself, so it outlives that one.
 * Whoever takes the last choice out for the user takes the note away first.
 */
int runtime_are_models_missing(const runtime_config_request *request, const cJSON *map, int *out_of_memory);

/** Has the note stand for request's plugin, writing nothing when it does; 0 with *refusal set, or NULL when memory ran out. */
int runtime_note_chosen_models(const runtime_config_request *request, cJSON **refusal);

#endif
