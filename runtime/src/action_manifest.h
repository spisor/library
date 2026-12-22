#ifndef RUNTIME_ACTION_MANIFEST_H
#define RUNTIME_ACTION_MANIFEST_H

#include "cJSON.h"

/**
 * The manifest of plugin at the version plugins, an object of id to version, gives it, read from cache; NULL with
 * *refusal set when host_id does not run the plugin or its manifest cannot be read, or with it NULL when memory runs
 * out.
 */
cJSON *runtime_manifest_among(const char *cache, const cJSON *plugins, const char *host_id, const char *plugin,
                              cJSON **refusal);

/**
 * runtime_manifest_among over the plugins a start of host_id resolves in environment, refused also as
 * runtime_places_of_environment and runtime_read_loader_layers refuse.
 */
cJSON *runtime_installed_manifest(const cJSON *environment, const char *host_id, const char *plugin, cJSON **refusal);

#endif
