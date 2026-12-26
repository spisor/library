#ifndef PROGRAM_ENVIRONMENT_H
#define PROGRAM_ENVIRONMENT_H

#include <stddef.h>

#include "cJSON.h"
#include "runtime/environment.h"

/**
 * @file
 * What a native host reads from an environment, an object of strings in UTF-8 as spisor_program_environment answers it
 * or a copy the program changed. A variable is found as the system finds it, on Windows in any case.
 */

/** What environment holds under name, an empty value too; NULL for nothing. */
const char *spisor_program_variable(const cJSON *environment, const char *name);

/** Has environment hold value under name in place of what it held; 0, with nothing changed, when memory runs out. */
int spisor_program_set_variable(cJSON *environment, const char *name, const char *value);

/**
 * environment as a service of the runtime takes it, *count variables that borrow its texts; freed with
 * spisor_memory_release, NULL when memory runs out.
 */
runtime_variable *spisor_program_variables(const cJSON *environment, size_t *count);

/** The folder of the user, USERPROFILE before HOME on Windows and HOME elsewhere; NULL when that names none. */
const char *spisor_program_user_home(const cJSON *environment);

/**
 * A place the application's home may be: the folder `variable` names, or the user's own when that is NULL, and in it
 * `below`, NULL for the folder itself. A relative path in the variable is refused, or passed over as if it were not set
 * with `passes_over_relative`, as the applications do that follow the XDG rules.
 */
typedef struct spisor_program_home_place {
    const char *variable;
    const char *below;
    int passes_over_relative;
} spisor_program_home_place;

/**
 * The home of the application, absolute and freed with spisor_memory_release: of `count` places in their order, at
 * least one, the first whose variable is set and not empty, or that lies in the user's folder and is there. When there
 * is none, the first in the user's folder, which the application would make. NULL with *refusal set for a relative path
 * or when nothing names a folder, and with it NULL when memory runs out.
 */
char *spisor_program_home(const cJSON *environment, const spisor_program_home_place *places, size_t count,
                          cJSON **refusal);

#endif
