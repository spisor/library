#ifndef RUNTIME_LAUNCH_NOTE_H
#define RUNTIME_LAUNCH_NOTE_H

#include "cJSON.h"

/**
 * @file
 * What a launch leaves in its application's environment, in the one variable RUNTIME_LAUNCH_NOTE, for the programs
 * started inside it: {loader, changed: {name: {set?, before?} | {secret: true}}}, each variable in which it differs from
 * the user's own, `set` as the launch left it and `before` as the user has it, either left out for none. Of one that
 * holds a secret, before or since, the name alone is noted, by that launch and by every one further in. A loader may add
 * members of its own.
 */

#define RUNTIME_LAUNCH_NOTE "SPISOR_LAUNCH"

/** The note `environment` carries, freed by the caller; NULL for none or one that is no JSON. */
cJSON *runtime_launch_note_in(const cJSON *environment);

/**
 * A copy of `environment` as the user has it: each variable that a launch this one runs inside of changed as it was
 * before, unless it was changed again since; one noted as a secret stays as it is (runtime_unrestored_names). Of that
 * launch's note the names of the secrets alone are left, no note for none. NULL when memory runs out.
 */
cJSON *runtime_users_environment(const cJSON *environment);

/** [name] of the variables runtime_users_environment leaves as a launch around this one did; NULL out of memory. */
cJSON *runtime_unrestored_names(const cJSON *environment);

/**
 * Adds the note of loader_id to `environment`, made from the user's own `before`; `secrets`, [name], NULL for none, are the
 * variables noted by their name alone, beside those a note in either environment has as secrets. 0 when memory runs out.
 */
int runtime_add_launch_note(cJSON *environment, const cJSON *before, const cJSON *secrets, const char *loader_id);

#endif
