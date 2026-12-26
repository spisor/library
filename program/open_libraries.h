#ifndef PROGRAM_OPEN_LIBRARIES_H
#define PROGRAM_OPEN_LIBRARIES_H

#include "cJSON.h"
#include "program/state.h"

/**
 * Loads each library the host.json of program lists, from where the set in use says it lies; 0 with *refusal set, or
 * with it NULL when memory runs out. program_close_libraries ends it either way.
 */
int program_open_libraries(spisor_program *program, cJSON **refusal);

void program_close_libraries(spisor_program *program);

#endif
