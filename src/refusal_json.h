#ifndef SPISOR_REFUSAL_JSON_H
#define SPISOR_REFUSAL_JSON_H

#include <stddef.h>

#include "cJSON.h"
#include "text_builder.h"

/** The {message, fix} a refusal is answered as, message being parts written one after another; NULL out of memory. */
cJSON *spisor_refusal_json(const char *const *parts, size_t count, const char *fix);

#endif
