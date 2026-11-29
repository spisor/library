#ifndef SPISOR_PATH_SEPARATOR_H
#define SPISOR_PATH_SEPARATOR_H

static inline int spisor_is_any_separator(char character) {
    return character == '/' || character == '\\';
}

static inline int spisor_is_host_separator(char character) {
#if defined(_WIN32)
    return character == '/' || character == '\\';
#else
    return character == '/';
#endif
}

#endif
