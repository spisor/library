#ifndef HOST_INTERFACE_RUN_H
#define HOST_INTERFACE_RUN_H

#include "host_context.h"

/**
 * Runs the interface over loader_id's home in this terminal, on `screen` or its home for NULL, and, when the user has
 * it start the application, launches that without an argument in the same terminal; the exit code of whichever ran
 * last. An install that has no interface launches the application at once when `launches_without` is 1.
 */
int host_run_interface(const host_context *context, const char *loader_id, const char *screen, int launches_without);

#endif
