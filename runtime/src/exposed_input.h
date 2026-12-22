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

#endif
