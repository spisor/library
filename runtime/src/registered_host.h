#ifndef RUNTIME_REGISTERED_HOST_H
#define RUNTIME_REGISTERED_HOST_H

#include "cJSON.h"
#include "runtime/registry.h"
#include "spisor/status.h"

/**
 * @file
 * What a host's layers read of its registration: the plugins it cannot run without, as {frontDoor?: <plugin>,
 * requires?: [<plugin>]} says, and whether its front door runs in a process that is not ours. A registration that is
 * NULL says nothing of all this.
 */

/** The index-th plugin the host cannot run without, the one holding its front door first, borrowed; NULL past the last. */
const char *runtime_required_plugin(const cJSON *registration, int index);

/** Whether the host cannot run without plugin id. */
int runtime_requires_plugin(const cJSON *registration, const char *id);

/**
 * Whether the host runs a session of plugins, as one with a front door does and one that says what it requires, if only
 * that this is nothing.
 */
int runtime_runs_session(const cJSON *registration);

/** Whether the front door runs inside the application itself. */
int runtime_serves_inside(const cJSON *registration);

/**
 * Adds to json, a registration's record, what registration says of its host.json: {label?, closing?, frontDoor?,
 * requires?, servesInside?}, nothing for one of the first shape. 0 when memory runs out.
 */
int runtime_add_host_facts(cJSON *json, const runtime_registration *registration);

/**
 * Adds to json, an identity to be registered, what standard, the host.json of a loader our program is not linked into,
 * says under other names: the application's label, its first plugin as the front door, the rest as what it requires,
 * and an entry that runs in the application's process as servesInside. 0 when memory runs out.
 */
int runtime_add_standard_facts(cJSON *json, const cJSON *standard);

/** Fills registration with what json, a record, says of the host.json, in storage; 0 when memory runs out. */
int runtime_fill_host_facts(void **storage, const cJSON *json, runtime_registration *registration);

/** Why what json, a record, says of the host.json cannot be registered, NULL when it can. */
const char *runtime_host_facts_defect(const cJSON *json);

#endif
