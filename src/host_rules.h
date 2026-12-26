#ifndef SPISOR_HOST_RULES_H
#define SPISOR_HOST_RULES_H

#include <stddef.h>

#include "spisor/path.h"

/** Whether the platform this runs on goes by the rules of Windows, for a call that is told which rules to follow. */
#if defined(_WIN32)
#define SPISOR_HOST_IS_WINDOWS 1
#else
#define SPISOR_HOST_IS_WINDOWS 0
#endif

/** spisor_path_join of two segments by the rules of the platform this runs on: freed; NULL out of memory. */
static inline char *spisor_joined_path(const char *left, const char *right) {
    const char *segments[2] = {left, right};
    return spisor_path_join(SPISOR_HOST_IS_WINDOWS, segments, 2);
}

#endif
