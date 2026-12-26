#ifndef PROGRAM_OWN_PLACE_H
#define PROGRAM_OWN_PLACE_H

#include "cJSON.h"
#include "program/state.h"

/**
 * Reads from the path of this executable where the program lies; 0 with *refusal set for one that no install stored, or
 * with it NULL when memory runs out. program_free_place frees it either way.
 */
int program_find_place(program_place *place, cJSON **refusal);

void program_free_place(program_place *place);

#endif
