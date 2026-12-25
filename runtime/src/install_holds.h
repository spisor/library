#ifndef RUNTIME_INSTALL_HOLDS_H
#define RUNTIME_INSTALL_HOLDS_H

#include "cJSON.h"
#include "spisor/status.h"

/**
 * @file
 * The versions an install stores before anything names them, each install's in its own file under
 * state/bundles/installs, so a sweep that runs meanwhile keeps them.
 *
 * @implNote No run record: a start takes one for a host that runs, and an open window for one that must be closed.
 */

/** The file of this process's next install, freed; NULL when memory runs out. */
char *runtime_hold_path(const char *state);

/**
 * Holds versions, an object of id to version, in file while this process lives, an hour at most unless held again;
 * REFUSED when it cannot be written, or OUT_OF_MEMORY.
 */
spisor_status runtime_hold_versions(const char *file, const cJSON *versions);

/** The versions every install under state holds now, as an array of objects; NULL when memory runs out. */
cJSON *runtime_held_versions(const char *state, double now, int *has_newer);

#endif
