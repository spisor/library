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
 * Has host reference itself and each of its plugins that run->draft holds, so none of them is swept, and enables those
 * in its home, but for one the user turned off, which stays off. The report lists what was enabled. 0 with *refusal
 * set, or with it NULL when memory runs out; nothing is done unless condition is met when the references are written.
 */
int runtime_settle_host_plugins(runtime_install_run *run, const runtime_plugged_host *host,
                                const runtime_lock_condition *condition, cJSON **refusal);

/** Reports each of host's plugins that the user turned off as unavailable; 0 only when memory runs out. */
int runtime_report_disabled_plugins(runtime_install_run *run, const runtime_plugged_host *host);

#endif
