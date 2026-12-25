#ifndef HOST_ABSENT_APPLICATIONS_H
#define HOST_ABSENT_APPLICATIONS_H

#include "cli/output.h"
#include "cJSON.h"

/**
 * Why row, one of the applications install's ecosystem reports, leaves its application absent, as {message, fix}: it is
 * missing, nothing here can install it, or its install failed. NULL for an application that is there or that the user
 * skipped, and with *out_of_memory set when memory ran out.
 */
cJSON *host_absence_of(const cJSON *row, int *out_of_memory);

/** Refuses each absent application of applications on standard error; the exit code, CLI_EXIT_DONE when none is. */
int host_refuse_absent_applications(const cJSON *applications);

#endif
