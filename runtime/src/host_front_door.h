#ifndef RUNTIME_HOST_FRONT_DOOR_H
#define RUNTIME_HOST_FRONT_DOOR_H

#include "cJSON.h"
#include "host_run.h"

/**
 * The environment a SERVE run of `run` hands its loader's application through the ready record. For the layer holding
 * the front door of a loader whose standard declares `application.proxy`, it is the proxy's `baseUrlVariable` set to
 * `http://127.0.0.1:<port>` and its placeholder's `variable` set to the placeholder token the front door, the
 * standard's first required plugin, accepts. The port is the one the front door declares it listens on: the `port`
 * access of its manifest with mode `listen`, whose target is a port number or `setting:<key>`. The token is what the
 * setting its manifest names as `frontDoor.placeholderAuthorization`, `setting:<key>`, holds after the placeholder's
 * `authorizationPrefix`, the text the application writes before the variable's value in its authorization. Each key is
 * read from the plugin's merged settings as its scope's config answers them. The standard is the one hosts.start read
 * and answered as the run's `standard`. Any other layer, and a loader whose standard declares no proxy, hands an empty
 * object. Whether the application has a login of its own, and the models it is handed, are each launch's to decide
 * (host_application_environment, runtime_front_door_models): one run serves every launch holding it, each in an
 * environment of its own.
 *
 * @implNote The declaration is read rather than the plugin asked: a front door listens before its activation answers,
 * on the port its declaration names, so once `started` is told it activated the declared port is the bound one. A
 * port the system picks (`any`) cannot be read this way, so it is refused like a missing declaration. The token is the
 * front door's own setting, so a user who changes it changes what the front door accepts and what its application is
 * handed at once (S-126).
 *
 * @return a new object; NULL with *refusal set to {message, fix} when the proxy does not hold its `baseUrlVariable`
 * or its placeholder's `variable` as text or its `authorizationPrefix` as a string, the standard requires no plugin, or
 * the front door is not among the run's plugins, has a manifest that cannot be read, declares no fixed port it listens
 * on or no setting holding its placeholder authorization, or names a setting that is not set, holds no port from 1 to
 * 65535 or holds no token after the prefix that has no space at either end and no control character; or with it NULL
 * when memory runs out.
 */
cJSON *runtime_front_door_environment(const runtime_host_run *run, cJSON **refusal);

/**
 * Fills *asks with whether the run holds a front door that lets in only who has the session's secret (session_entry.h), as
 * its manifest says with `frontDoor.entry`, `path`, the only way there is; 0 when memory runs out.
 */
int runtime_front_door_asks_entry(const runtime_host_run *run, int *asks);

/** The id of the loader's front door in the run, borrowed; NULL for a run without it or a loader without a proxy. */
const char *runtime_front_door_of(const runtime_host_run *run);

/**
 * Sees to it, before the plugins of run activate, that the port its front door's setting names can be listened on: one
 * another program holds is replaced in the settings by a free one, and *notice then says so for the user, freed. Does
 * nothing for a layer without the front door, a loader without a proxy, a port that is no setting, and a setting that
 * cannot be read or written, which the front door's own start refuses. 0 when memory runs out.
 *
 * @implNote Written to the application layer, since the portable one can be another machine's too, where the port is
 * free. A front door this run replaces ended before the run was planned, so the port it had is free again. One that ended
 * itself as it hung (host_run_leaving.h) may still hold it for a moment, so a taken port is given 2 seconds to be let go.
 */
int runtime_settle_front_door_port(const runtime_host_run *run, char **notice);

#endif
