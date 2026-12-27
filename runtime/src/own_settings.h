#ifndef RUNTIME_OWN_SETTINGS_H
#define RUNTIME_OWN_SETTINGS_H

#include "cJSON.h"
#include "hosts_lock.h"

/** The settings in the home of the registered host `host`, which no other host reads. */
typedef struct runtime_own_settings {
    const char *state;
    const char *host;
    const char *home;
} runtime_own_settings;

/**
 * Enables every plugin of ids, an array of strings, in the application layer of settings, all of them or none,
 * recording each and the folders and lock file made for it as changes of the host, so that removing the host takes back
 * what the user left as it was: 1, or 0 with *refusal set, or with it NULL when memory runs out. Nothing is done unless
 * condition, which may be NULL, is met. The caller must not hold runtime_hosts_lock.
 */
int runtime_enable_in_own_settings(const runtime_own_settings *settings, const cJSON *ids,
                                   const runtime_lock_condition *condition, cJSON **refusal);

#endif
