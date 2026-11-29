#ifndef SPISOR_PATH_SEPARATOR_H
#define SPISOR_PATH_SEPARATOR_H

/** Whether a character separates path segments on either platform: a slash or a backslash. */
static inline int spisor_is_any_separator(char character) {
    return character == '/' || character == '\\';
}

/** Whether a character separates path segments on the platform this runs on: a backslash only on Windows. */
static inline int spisor_is_host_separator(char character) {
#if defined(_WIN32)
    return character == '/' || character == '\\';
#else
    return character == '/';
#endif
}

#endif
