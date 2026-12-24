#ifndef RUNTIME_HOST_ADVICE_H
#define RUNTIME_HOST_ADVICE_H

#include "cJSON.h"

/**
 * @file
 * A fix names spisor-host as `spisor-host <command>`, which is not on the user's PATH. Where a person reads it, it
 * stands as the path of an installed one, which they can run as it is written.
 */

/** Mends a set whatever is wrong with it: installs again what the recorded catalog sources list. */
#define RUNTIME_MEND_FIX "close every window, then run spisor-host update"

/** What mends an install where no spisor-host is left to run. */
#define RUNTIME_RELEASE_FIX "run the install script of the release again"

/**
 * The executable of the spisor-host to name in cache: the version in use when it is installed, else the newest that
 * is; freed, and made runnable, which on POSIX a stored one is only once it was started. NULL when none is, and NULL
 * with *out_of_memory set when memory runs out.
 *
 * @implNote Only ever named for the user to run, never started, so the newest on disk is no second decision about what
 * runs.
 */
char *runtime_host_to_name(const char *cache, int *out_of_memory);

/** RUNTIME_MEND_FIX as the user can run it, or RUNTIME_RELEASE_FIX where none is left; freed, NULL out of memory. */
char *runtime_runnable_mend_fix(const char *cache);

/** Whether fix tells the user to run spisor-host. */
int runtime_names_host(const char *fix);

/** fix with every `spisor-host <command>` naming executable, freed; NULL when memory runs out. */
char *runtime_named_fix(const char *fix, const char *executable);

/** Rewrites every member `fix` in value, at any depth, as runtime_named_fix does; 0 when memory runs out. */
int runtime_name_every_fix(cJSON *value, const char *executable);

#endif
