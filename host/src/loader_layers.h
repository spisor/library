#ifndef HOST_LOADER_LAYERS_H
#define HOST_LOADER_LAYERS_H

#include "loader_start.h"

/**
 * The start of each layer the loader's plugins run in, as host_session_layers answers them, none for a loader without
 * plugins; NULL with *refusal set when a layer of a loader with required plugins cannot be started, before anything is.
 * One without them has why said to caller, and no layer.
 */
cJSON *host_loader_layers(const host_context *context, const host_caller *caller, const char *loader_id,
                          const loader_start *loader, cJSON **refusal);

#endif
