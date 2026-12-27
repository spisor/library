#ifndef HOST_LOADER_START_H
#define HOST_LOADER_START_H

#include "cJSON.h"
#include "host_context.h"
#include "session_caller.h"

/** What a start of a loader settled before it runs anything. */
typedef struct loader_start {
    cJSON *registration;
    cJSON *plugins;
    cJSON *standard;
    char *version;
} loader_start;

/**
 * What every start of loader id does, a launch or the application's own hook: switches it to the version
 * its references schedule (loader_versions.h), registers it at that version, requesting its commands again,
 * and reads that version's host.json; 1, or 0 with *refusal set. A registration that cannot be written is
 * said to caller and the start carries on. Only a launch starts the plugins.
 */
int host_start_loader(const host_context *context, const runtime_caller *caller, const char *id, loader_start *start,
                      cJSON **refusal);

/** The host.json of the version loader id is registered at, which changes nothing; NULL with *refusal set. */
cJSON *host_registered_standard(const host_context *context, const char *id, cJSON **refusal);

void host_finish_loader(loader_start *start);

#endif
