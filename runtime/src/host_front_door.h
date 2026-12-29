#ifndef RUNTIME_HOST_FRONT_DOOR_H
#define RUNTIME_HOST_FRONT_DOOR_H

#include "cJSON.h"
#include "host_run.h"

/**
 * Sets *front_door to how the front door that `run` holds is reached, {address, authorization?,
 * authorizationSetting?}, or to NULL for a run without one and for one that declares no port it listens on, as one inside its application. The address is
 * `http://127.0.0.1:<port>`, the port that of the first `port` access of its manifest with mode `listen`, whose target
 * is a port number or `setting:<key>`. The authorization is the whole of what the setting its manifest names as
 * `frontDoor.placeholderAuthorization`, `setting:<key>`, holds, and the setting that key, both absent for one that names none. Each key is read from
 * the plugin's merged settings as its scope's config answers them. Which variables the application takes them in, and
 * whether it has a login of its own, are each launch's to decide: one run serves every launch holding it.
 *
 * @implNote The declaration is read rather than the plugin asked: a front door listens before its activation answers,
 * on the port its declaration names, so once `started` is told it activated the declared port is the bound one. A
 * port the system picks (`any`) cannot be read this way, so it is refused. The authorization is the front door's own
 * setting, so a user who changes it changes what the front door accepts and what its application is handed at once.
 *
 * @return 1; 0 with *refusal set to {message, fix} when the front door is not among the run's plugins, has a manifest
 * that cannot be read, listens on no fixed port, names something else than a setting as the one of its authorization,
 * or names a setting that is not set, holds no port from 1 to 65535 or holds no authorization a header can carry; or
 * with it NULL when memory runs out.
 */
int runtime_front_door(const runtime_host_run *run, cJSON **front_door, cJSON **refusal);

/**
 * Fills *asks with whether the run holds a front door that lets in only who has the session's secret (session_entry.h), as
 * its manifest says with `frontDoor.entry`, `path`, the only way there is; 0 when memory runs out.
 */
int runtime_front_door_asks_entry(const runtime_host_run *run, int *asks);

/** The id of the loader's front door in the run, borrowed; NULL for a run without one. */
const char *runtime_front_door_of(const runtime_host_run *run);

/**
 * Sees to it, before the plugins of run activate, that the port its front door's setting names can be listened on: one
 * another program holds is replaced in the settings by a free one, and *notice then says so for the user, freed. Does
 * nothing for a layer without the front door, a port that is no setting, and a setting that
 * cannot be read or written, which the front door's own start refuses. 0 when memory runs out.
 *
 * @implNote Written to the application layer, since the portable one can be another machine's too, where the port is
 * free. A front door this run replaces ended before the run was planned, so the port it had is free again. One that ended
 * itself as it hung (host_run_leaving.h) may still hold it for a moment, so a taken port is given 2 seconds to be let go.
 */
int runtime_settle_front_door_port(const runtime_host_run *run, char **notice);

#endif
