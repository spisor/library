#ifndef HOST_LAUNCH_H
#define HOST_LAUNCH_H

#include "host_context.h"

/**
 * Starts loader_id as every start does, holds the hosts it keeps running, runs the application as this
 * process's child with arguments, and answers the application's exit code once the holds are dropped.
 * Whatever can be refused (no registration, no application on the PATH, a layer of required plugins that
 * cannot be started) is refused before anything is held or started.
 */
int host_launch(const host_context *context, const char *loader_id, int count, char **arguments);

#endif
