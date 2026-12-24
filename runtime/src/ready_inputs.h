#ifndef RUNTIME_READY_INPUTS_H
#define RUNTIME_READY_INPUTS_H

#include "cJSON.h"

/**
 * Makes input ready to be given to action: a `list` given as text becomes the list its commas part, and a `choice` is
 * refused unless it is one of its choices; 1, or 0 with *refusal set, or with it NULL when memory runs out.
 */
int runtime_ready_inputs(const cJSON *description, const char *action, cJSON *input, cJSON **refusal);

#endif
