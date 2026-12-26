#ifndef RUNTIME_PROCESS_IMAGE_H
#define RUNTIME_PROCESS_IMAGE_H

#include <stddef.h>

/**
 * The executable the process pid runs, its separators made `/`; NULL when it cannot be read, freed otherwise.
 *
 * @implNote A file of its own, defining _DARWIN_C_SOURCE before any header: libproc.h's headers use the BSD types
 * (u_int, u_short) that the strict POSIX definition every other file makes hides on macOS.
 */
char *runtime_process_image_of(long pid);

/** The same into path, allocating nothing; 0 when it cannot be read or does not fit. */
int runtime_read_process_image(long pid, char *path, size_t capacity);

#endif
