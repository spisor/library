#ifndef RUNTIME_HOST_PATH_H
#define RUNTIME_HOST_PATH_H

#include <stddef.h>

#include "paths.h"
#include "spisor/path.h"

/** spisor_path_join of `count` segments by the rules of the platform this runs on: freed; NULL out of memory. */
static inline char *runtime_joined_segments(const char *const *segments, size_t count) {
    return spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, count);
}

/** runtime_joined_segments of two segments. */
static inline char *runtime_joined(const char *left, const char *right) {
    const char *segments[2] = {left, right};
    return runtime_joined_segments(segments, 2);
}

#endif
