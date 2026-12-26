#ifndef SPISOR_EXECUTABLE_PATH_H
#define SPISOR_EXECUTABLE_PATH_H

/** The path of this process's own executable, freed; NULL when the OS will not say. */
char *spisor_own_executable(void);

#endif
