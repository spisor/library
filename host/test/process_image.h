#ifndef HOST_TEST_PROCESS_IMAGE_H
#define HOST_TEST_PROCESS_IMAGE_H

/**
 * The executable the process pid runs, its separators made `/`; NULL when it cannot be read, freed otherwise.
 *
 * @implNote A file of its own, defining _DARWIN_C_SOURCE before any header: libproc.h's headers use the BSD types
 * (u_int, u_short) that the strict POSIX definition every other test file makes hides on macOS.
 */
char *process_image_of(long pid);

#endif
