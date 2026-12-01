#ifndef SPISOR_MODEL_MAP_H
#define SPISOR_MODEL_MAP_H

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file
 * The one shape of a stored model map, as a user stores it in a front door's settings: an object of slot names, each
 * a tier or `default`, to chains. A chain is an array of entries, empty included, served in order; an entry is an
 * object holding `provider` and `model`, each a non-empty string, and, when present, `name`, a string. Other members
 * of an entry are not read. Every reader of a stored map reads it through these, so a map of any other shape is
 * refused or skipped where it is read and never reshaped into this one.
 */

/** Whether entry is one entry of a chain. */
int spisor_model_map_is_entry(const cJSON *entry);

/** Whether chain is one chain: an array whose every element is an entry. */
int spisor_model_map_is_chain(const cJSON *chain);

/** The entry a chain serves first: its first element when chain is a chain holding one, NULL otherwise. */
const cJSON *spisor_model_map_primary(const cJSON *chain);

/**
 * What is wrong with map: NULL when it is a stored model map, "" when it is no object, else the name of its first slot
 * whose value is no chain.
 */
const char *spisor_model_map_fault(const cJSON *map);

#ifdef __cplusplus
}
#endif

#endif
