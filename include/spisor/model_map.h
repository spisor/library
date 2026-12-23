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
 * object holding either `ownLogin`, true, for the application's own service on the login the application sends, or
 * `provider` and `model`, each a non-empty string, and, when present, `name`, a string. Other members of an entry are not
 * read. Every reader of a stored map reads it through these, so a map of any other shape is refused or skipped where it is
 * read and never reshaped into this one.
 */

/**
 * The same shape in the vocabulary of spisor/setting_shape.h, which the setting holding a model map declares as its
 * `shape`; a test holds every model map vector to the same verdict through both.
 */
#define SPISOR_MODEL_MAP_SHAPE                                                                                    \
    "{\"record\": {\"list\": {\"any\": [{\"fields\": {\"ownLogin\": \"on\"}, \"required\": [\"ownLogin\"]}, "             \
    "{\"fields\": {\"provider\": \"non-empty-text\", \"model\": \"non-empty-text\", \"name\": \"text\"}, "                \
    "\"required\": [\"provider\", \"model\"]}]}}}"

/** Whether entry is one entry of a chain. */
int spisor_model_map_is_entry(const cJSON *entry);

/** Whether entry is the application's own login, which names no provider and no model. */
int spisor_model_map_is_own_login(const cJSON *entry);

/** Whether chain is one chain: an array whose every element is an entry. */
int spisor_model_map_is_chain(const cJSON *chain);

/** Whether chain is a chain that holds the application's own login, at any place. */
int spisor_model_map_holds_own_login(const cJSON *chain);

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
