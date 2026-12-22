#ifndef HOST_SESSION_READY_H
#define HOST_SESSION_READY_H

#include "cJSON.h"
#include "host_context.h"

/**
 * The environment the session host of host_id, running as pid, publishes once it is ready, an object of
 * strings and empty when it has nothing to publish; NULL with *refusal set when it publishes a refusal or
 * is not ready in time. A record an earlier run of the host left, naming another pid, is waited past.
 */
cJSON *host_await_session_environment(const host_context *context, const char *host_id, double pid, cJSON **refusal);

/**
 * Waits as host_await_session_environment does until the session host of host_id, running as pid, published that its
 * run is planned and recorded, or that it is ready; an empty object, or NULL with *refusal set as that refuses.
 */
cJSON *host_await_session_planned(const host_context *context, const char *host_id, double pid, cJSON **refusal);

/**
 * A copy of base with every variable of published set over it, the published value winning; NULL when
 * memory runs out.
 *
 * @implNote On Windows a name matches ignoring case, since the environment does, so Path published over
 * PATH replaces it instead of standing beside it.
 */
cJSON *host_overlay_environment(const cJSON *base, const cJSON *published);

/**
 * The environment the application of `standard` starts with: base with published, then models, set over it as
 * host_overlay_environment sets each, but for the variable of the standard's `application.proxy.placeholder` when the
 * application has a login of its own in base, as host_has_own_login decides from the proxy's `ownLogin`; NULL when
 * memory runs out.
 *
 * @implNote The launch decides it, never the front door's run: one run serves every launch holding it, and each
 * launch starts its application in an environment of its own.
 */
cJSON *host_application_environment(const cJSON *base, const cJSON *published, const cJSON *models,
                                    const cJSON *standard);

#endif
