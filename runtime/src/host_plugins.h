#ifndef RUNTIME_HOST_PLUGINS_H
#define RUNTIME_HOST_PLUGINS_H

#include "cJSON.h"
#include "hosts_lock.h"
#include "install_run.h"

/** A host with a home of its own, and `plugins`, the ids it cannot run without. */
typedef struct runtime_plugged_host {
    const char *id;
    const char *version;
    const char *home;
    const cJSON *plugins;
} runtime_plugged_host;

/**
 * Has host reference itself and each of its plugins that run->draft holds, so none of them is swept: 1 with *enabling,
 * which the caller frees, the ids of those runtime_enable_host_plugins has to enable once host is registered, none
 * the user turned off among them. 0 with *refusal set, or with it NULL when memory runs out; nothing is done unless
 * condition is met when the references are written.
 */
int runtime_settle_host_plugins(runtime_install_run *run, const runtime_plugged_host *host,
                                const runtime_lock_condition *condition, cJSON **enabling, cJSON **refusal);

/**
 * Enables each plugin of enabling in the home of host, which is registered, as runtime_enable_in_own_settings does, and
 * lists it in the report.
 */
int runtime_enable_host_plugins(runtime_install_run *run, const runtime_plugged_host *host, const cJSON *enabling,
                                const runtime_lock_condition *condition, cJSON **refusal);

/** Reports each of host's plugins that the user turned off as unavailable; 0 only when memory runs out. */
int runtime_report_disabled_plugins(runtime_install_run *run, const runtime_plugged_host *host);

#endif
