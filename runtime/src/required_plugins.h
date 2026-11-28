#ifndef RUNTIME_REQUIRED_PLUGINS_H
#define RUNTIME_REQUIRED_PLUGINS_H

#include "cJSON.h"

/** Whether values, merged settings, set plugins.<id>.enabled to true. */
int runtime_plugin_enabled(const cJSON *values, const char *id);

/** The settings key plugins.<id>.enabled, freed; NULL when memory runs out. */
char *runtime_plugin_enabled_key(const char *id);

/**
 * Checks that every plugin the loader's standard requires is installed under cache and enabled in the settings of the
 * loader's home over portable. 1 when each is; 0 with *refusal set naming the first that is
 * not and how to fix it, or with none when memory runs out.
 *
 * @implNote Not installed is judged before not enabled, since an enable switch means nothing for a plugin that is not
 * there. The fix is installing again, which installs every required plugin, from a placeholder catalog, because a
 * registration records no catalog source.
 */
int runtime_check_required_plugins(const char *cache, const char *portable, const char *loader_id,
                                   const char *loader_home, const cJSON *standard, cJSON **refusal);

#endif
