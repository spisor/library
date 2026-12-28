#ifndef PROGRAM_SERVICE_REFUSAL_H
#define PROGRAM_SERVICE_REFUSAL_H

#include "cJSON.h"
#include "spisor/status.h"

/**
 * The {message, fix} for the user of a service that declined with status, why it did in refusal, which stays the caller's
 * to release; NULL when memory ran out, there or here.
 */
cJSON *spisor_program_service_refusal(spisor_status status, const spisor_refusal *refusal);

#endif
