#ifndef RUNTIME_INSTALL_NATIVE_HOSTS_H
#define RUNTIME_INSTALL_NATIVE_HOSTS_H

#include "cJSON.h"
#include "install_run.h"

/** Whether item, a catalog's, is a native host (native_host.h). */
int runtime_is_native_host_item(const cJSON *item);

/** Whether item, a native host, has a build for run's platform at the version this run would store. */
int runtime_has_native_build(const runtime_install_run *run, const cJSON *item);

/**
 * Whether each of run->hosts, the hosts the user chose, is a native host of the catalog; 0 with *refusal naming the
 * first that is none and the hosts there are, or with it NULL when memory runs out.
 */
int runtime_install_knows_hosts(const runtime_install_run *run, cJSON **refusal);

/**
 * Stores every native host of the catalog that is in use or chosen, with the plugins, the libraries and the pages its
 * manifest names, and has it boot those libraries. A host whose manifest is wrong, or that names a plugin no catalog
 * lists, is reported, leaves the draft incomplete and is not in it, since a first install switches to what it could
 * store. One stored is noted in unfinished, since its program is still to register it. Each other one with a build for
 * this platform goes into the report's offeredHosts, a row of its {id, label}. 0 only when memory runs out.
 */
int runtime_install_store_native_hosts(runtime_install_run *run, cJSON *unfinished);

#endif
