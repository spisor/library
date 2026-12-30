#ifndef PROGRAM_PORTABLE_H
#define PROGRAM_PORTABLE_H

#include "program/program.h"

/**
 * The folder of the settings and accounts the user takes along to another machine, as `places` answers it for the
 * environment of program, in *portable, freed with spisor_memory_release; 0 with *refusal set, or with it NULL when
 * memory runs out. `command`, what the user typed, is what a refusal names.
 */
int spisor_program_find_portable(spisor_program *program, const char *command, char **portable, cJSON **refusal);

#endif
