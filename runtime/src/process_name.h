#ifndef RUNTIME_PROCESS_NAME_H
#define RUNTIME_PROCESS_NAME_H

#include <stdint.h>

/**
 * The name of the program the running process pid was started from, without its folder and without .exe, freed; NULL when
 * none runs, it cannot be told or memory runs out. What a terminal would not show as it is stands in it as a question mark.
 */
char *runtime_process_name(uint32_t pid);

#endif
