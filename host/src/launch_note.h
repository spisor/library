#ifndef HOST_LAUNCH_NOTE_H
#define HOST_LAUNCH_NOTE_H

#include "cJSON.h"

/**
 * @file
 * What a launch leaves in its application's environment, in the one variable HOST_LAUNCH_NOTE, for the programs started
 * inside it: {loader, set: {name: value}, told: [line]}, the variables it set over the user's own and what it told the
 * user before the application drew over it, the first few thousand bytes of it, since a system refuses to start a
 * program with a variable too long.
 */

#define HOST_LAUNCH_NOTE "SPISOR_LAUNCH"

/**
 * A copy of `environment` as the user has it: without the note of a launch this one runs inside of, and without each
 * variable that launch set that still holds the value it set; NULL when memory runs out.
 */
cJSON *host_users_environment(const cJSON *environment);

/** Adds the note of loader_id to `environment`, made from the user's own `before`; 0 when memory runs out. */
int host_add_launch_note(cJSON *environment, const cJSON *before, const char *loader_id, const cJSON *told);

/** What the launch of loader_id told, from the note `environment` carries, one line after another, freed; NULL for nothing. */
char *host_told_at_launch(const cJSON *environment, const char *loader_id);

#endif
