#ifndef SPISOR_EXECUTABLE_PATH_H
#define SPISOR_EXECUTABLE_PATH_H

/**
 * The path of this process's own executable, freed; NULL when the OS will not say, or with *out_of_memory set when
 * memory runs out.
 */
char *spisor_own_executable(int *out_of_memory);

#endif
