#ifndef RUNTIME_CHOSEN_MODELS_H
#define RUNTIME_CHOSEN_MODELS_H

#include "cJSON.h"
#include "config.h"

/**
 * @file
 * The note that the user chose models, `plugins.<front door>.modelsChosen` in the ecosystem settings of the layer the map is
 * set in: whoever shares the map shares the note, and it lies in another file than the map, so it outlives that one. In every
 * request here `model_map` is the key of the front door's setting that holds the map.
 */

/** The setting a front door's manifest names as holding its model map, NULL when it names none. */
const char *runtime_model_map_setting(const cJSON *manifest);

/** Whether the stored `map` holds a target for any slot; one of another shape is no missing choice, so it counts as one. */
int runtime_is_any_model_chosen(const cJSON *map);

/** Whether the request's key is the model map's, lies in the map or holds it. */
int runtime_reaches_model_map(const runtime_config_request *request);

/**
 * Tells in *why, freed, as a clause with the ways on, that `map`, as the settings hold it now, lacks what the user chose: it
 * names no model while the note stands, or while it cannot be told whether it does. NULL for a map that says what the user
 * wants. @return OK; OUT_OF_MEMORY.
 */
spisor_status runtime_tell_missing_models(const runtime_config_request *request, const cJSON *map, char **why);

/** As runtime_tell_missing_models of the map as request's settings hold it, *why telling also when they cannot be read. */
spisor_status runtime_tell_models_in_doubt(const runtime_config_request *request, char **why, spisor_refusal *refusal);

/**
 * runtime_config_set_value for a key that reaches the model map, with the note.
 *
 * @implNote The note is first when a model is chosen and last when none is any more, so a write cut short leaves a refusal the
 * user can end, never a prompt that goes where nobody chose. Nothing is written while the note's file cannot be read.
 */
spisor_status runtime_set_noting_models(const runtime_config_request *request, cJSON **previous, int *secret,
                                        spisor_refusal *refusal);

/** Has the note stand for a map that was stored in any other way, unless the map names no model any more by then. */
spisor_status runtime_note_stored_models(const runtime_config_request *request, spisor_refusal *refusal);

#endif
