#ifndef RUNTIME_PAGES_OFFER_H
#define RUNTIME_PAGES_OFFER_H

#include "pages/action_run.h"

/**
 * What the plugin at version, installed in the cache, says it wants to access, a copy of its manifest's `access`, an empty
 * list for nothing. NULL with *refusal set for a manifest that cannot be read, or with it NULL when memory runs out.
 */
cJSON *runtime_pages_access_of(const cJSON *places, const char *plugin, const char *version, cJSON **refusal);

/**
 * Starts fetching the plugin on offer into the cache, which has no host run it, to answer what it wants to access as
 * runtime_pages_access_of does. NULL when memory or threads run out.
 */
runtime_pages_run *runtime_pages_look_run(const runtime_pages_run_place *place, const char *plugin);

/** Whether access is what the user agreed to; 0 with *refusal set, or with it NULL when memory runs out. */
int runtime_pages_is_agreed(const cJSON *access, const cJSON *agreed, const char *plugin, cJSON **refusal);

/**
 * Starts installing the plugin for the host and switching it on, answering as runtime_install_plugins does, refused where
 * it by now wants to access something else than agreed, which is copied. NULL as above.
 */
runtime_pages_run *runtime_pages_install_run(const runtime_pages_run_place *place, const char *plugin,
                                             const cJSON *agreed);

#endif
