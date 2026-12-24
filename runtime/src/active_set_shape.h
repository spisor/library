#ifndef RUNTIME_ACTIVE_SET_SHAPE_H
#define RUNTIME_ACTIVE_SET_SHAPE_H

#include "cJSON.h"

/**
 * Whether set has the shape active_set.h names, each member it holds being what every reader takes it for. A member
 * it lacks is no fault: spisor-host 0.1.0 wrote only the first two.
 */
int runtime_is_active_set(const cJSON *set);

#endif
