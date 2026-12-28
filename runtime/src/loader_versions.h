#ifndef RUNTIME_LOADER_VERSIONS_H
#define RUNTIME_LOADER_VERSIONS_H

#include "cJSON.h"
#include "launch_place.h"

/**
 * Switches loader id and its plugins to the versions its references schedule, once those are installed, keeping the ones
 * it ran for rollback (updates.apply); 1 with *plugins, {id: version} of those its settings enable, and *version, what a
 * start runs from then on, NULL when none is recorded, or 0 with *refusal set, or with it NULL when memory runs out.
 * The caller frees both either way.
 *
 * @implNote The run record updates.apply writes for this process is removed at once: the references file
 * already keeps the version this start runs, and nothing here stamps a record while it lives.
 */
int runtime_switch_loader_version(const runtime_launch_place *place, const char *id, const cJSON *registration,
                                  cJSON **plugins, char **version, cJSON **refusal);

/**
 * Switches the plugins of loader id as runtime_switch_loader_version does, for its program that runs at version already:
 * {id: version} of those its settings enable, freed by the caller. NULL with *refusal set and nothing switched where
 * another version of the loader is in use, or with it NULL when memory runs out.
 */
cJSON *runtime_switch_plugin_versions(const runtime_launch_place *place, const char *id, const cJSON *registration,
                                      const char *version, cJSON **refusal);

#endif
