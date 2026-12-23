#ifndef RUNTIME_ACTIVE_VERSIONS_H
#define RUNTIME_ACTIVE_VERSIONS_H

#include "cJSON.h"

/**
 * {<id>: [<version>]}: of each plugin and host the version a start may run, that of the active set and never merely the
 * newest installed. Beside it stands the version the user pinned, and the one the catalog lists as a plugin's latest
 * while runtime_updates_plugins_alone says so, each only when it is installed. settings and catalog may be NULL. NULL
 * when memory runs out.
 */
cJSON *runtime_active_versions(const char *cache, const cJSON *settings, const cJSON *catalog);

/** runtime_active_versions for the plugins candidates chooses, an array of {id, pin?}. */
cJSON *runtime_versions_to_run(const char *cache, const cJSON *candidates, const cJSON *catalog);

/**
 * Whether a plugin may move to the catalog's latest by itself: the catalog lists every host and library of the set at
 * the version the set holds. Otherwise a plugin of the new set would run in the hosts of the old one, so all of them
 * wait for an install to switch the whole set.
 */
int runtime_updates_plugins_alone(const cJSON *set, const cJSON *catalog);

/** The first host or library the catalog lists at another version than the set holds, NULL for none. */
const cJSON *runtime_item_ahead_of(const cJSON *set, const cJSON *catalog);

/** The version of id among versions, what runtime_active_versions answers; NULL for none. */
const char *runtime_first_version(const cJSON *versions, const char *id);

#endif
