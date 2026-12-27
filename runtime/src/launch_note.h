#ifndef RUNTIME_LAUNCH_NOTE_H
#define RUNTIME_LAUNCH_NOTE_H

#include "cJSON.h"

/**
 * @file
 * What a launch leaves in its application's environment, in the one variable RUNTIME_LAUNCH_NOTE, for the programs started
 * inside it: {loader, set: {name: value}}, the variables it set over the user's own. A loader may add members of its own.
 */

#define RUNTIME_LAUNCH_NOTE "SPISOR_LAUNCH"

/** The note `environment` carries, freed by the caller; NULL for none or one that is no JSON. */
cJSON *runtime_launch_note_in(const cJSON *environment);

/**
 * A copy of `environment` as the user has it: without the note of a launch this one runs inside of, and without each
 * variable that launch set that still holds the value it set; NULL when memory runs out.
 */
cJSON *runtime_users_environment(const cJSON *environment);

/** Adds the note of loader_id to `environment`, made from the user's own `before`; 0 when memory runs out. */
int runtime_add_launch_note(cJSON *environment, const cJSON *before, const char *loader_id);

#endif
