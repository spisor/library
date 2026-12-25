#ifndef HOST_LOADER_LAYERS_H
#define HOST_LOADER_LAYERS_H

#include "loader_start.h"

/**
 * {host id: start} for every background host the loader's host.json names, then for each layer its plugins run in,
 * under that layer's identity; NULL with *refusal set when a background host or a layer of a loader with required
 * plugins cannot be started, before anything is. *layers is the layers, in the order hosts' layer_start answered them,
 * the front door's first, and starts holds them in that order after the background hosts.
 */
cJSON *host_loader_starts(const host_context *context, const char *loader_id, const loader_start *loader,
                          cJSON **layers, cJSON **refusal);

#endif
