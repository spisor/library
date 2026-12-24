#ifndef RUNTIME_EXPOSED_INPUT_H
#define RUNTIME_EXPOSED_INPUT_H

#include "cJSON.h"

/** text, an action's input, as an object; NULL with *refusal set for any other, or with it NULL when memory runs out. */
cJSON *runtime_input_object(const char *text, cJSON **refusal);

/**
 * Refuses an input, an object or NULL, that cannot go to action on a command line, naming no value: the manifest's
 * inputs cannot be read, it declares no such action, or the input holds one the action declares as a secret or, when
 * the action declares its inputs, one it does not declare. NULL when it can, or with *out_of_memory set.
 */
cJSON *runtime_exposed_input_refusal(const cJSON *description, const char *action, const cJSON *input,
                                     int *out_of_memory);

/**
 * Refuses the first input that action declares, is not optional, and stands neither in input, an object, nor in the
 * argument the action's own call declares; its secrets are asked after only when with_secrets is set. NULL when it
 * lacks none, or with *out_of_memory set. An empty text and a blank secret in input count as left out.
 */
cJSON *runtime_missing_input_refusal(const cJSON *description, const char *action, const cJSON *input, int with_secrets,
                                     int *out_of_memory);

#endif
