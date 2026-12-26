#ifndef SPISOR_WINDOWS_ATTRIBUTES_H
#define SPISOR_WINDOWS_ATTRIBUTES_H

#include <windows.h>

/** @file What the attributes of an entry say it is itself: a link, or any other reparse point, is neither a directory nor a file. */

static inline int spisor_is_reparse_point(DWORD attributes) {
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

static inline int spisor_is_real_directory(DWORD attributes) {
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 && !spisor_is_reparse_point(attributes);
}

static inline int spisor_is_real_file(DWORD attributes) {
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && !spisor_is_reparse_point(attributes);
}

#endif
