#ifndef RUNTIME_INSTALL_REQUIRED_H
#define RUNTIME_INSTALL_REQUIRED_H

#include "cJSON.h"
#include "install_run.h"

/** The first of plugins, an array of ids, that neither the catalog lists as a plugin nor the draft holds; or NULL. */
const cJSON *runtime_install_first_unlisted_plugin(const runtime_install_run *run, const cJSON *plugins);

/** The refusal of id, a `kind` as the user is told, for the plugin it cannot run without; NULL when memory runs out. */
cJSON *runtime_install_unlisted_plugin_refusal(const char *kind, const char *id, const char *plugin);

/**
 * Stores each of plugins into run's draft; one whose language the catalog lists no host for is reported and not stored,
 * which leaves the draft incomplete. 0 only when memory runs out.
 */
int runtime_install_store_required_plugins(runtime_install_run *run, const cJSON *plugins);

/** Reports refusal of the item id, which leaves the draft incomplete; 0 when memory runs out, as with no refusal. */
int runtime_install_refuse_item(runtime_install_run *run, const char *id, cJSON *refusal);

#endif
