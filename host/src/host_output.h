#ifndef HOST_OUTPUT_H
#define HOST_OUTPUT_H

#include "cli/output.h"
#include "cJSON.h"

#define HOST_REINSTALL_FIX "run spisor-host update"

/** cli_print_json of value with every fix in it as host_name_program_by says. */
void host_print_json(const cJSON *value);

/**
 * Has every fix printed from now on name spisor-host by what executable answers, freed by the caller, so that the user
 * can run it as it stands; NULL where none is installed, which has the fix name the release's install script instead.
 */
void host_name_program_by(char *(*executable)(void));

/** fix as the user can run it, freed, by what host_name_program_by said; NULL when memory runs out. */
char *host_shown_fix(const char *fix);

/** text, which may hold more than a fix, with every fix in it as the user can run it; freed, NULL out of memory. */
char *host_shown_text(const char *text);

/** cli_misuse with spisor-host's usage. */
int host_misuse(const char *message);

#endif
