#ifndef HOST_SESSION_READY_H
#define HOST_SESSION_READY_H

#include "cJSON.h"
#include "host_context.h"

/**
 * A copy of base with every variable of published set over it, the published value winning; NULL when
 * memory runs out.
 *
 * @implNote On Windows a name matches ignoring case, since the environment does, so Path published over
 * PATH replaces it instead of standing beside it.
 */
cJSON *host_overlay_environment(const cJSON *base, const cJSON *published);

/**
 * The variables of `standard`'s `application.proxy` that name the front door to its application, as the host of
 * registration published it in front_door, {address?, authorization?, authorizationSetting?}: its `baseUrlVariable` set to the address and its
 * placeholder's `variable` to what follows the `authorizationPrefix` in the authorization, which the application writes
 * itself; none for a standard without a proxy or a front door without an address. NULL with *refusal set when the
 * authorization is no such prefix with a token after it, or with it NULL when memory runs out.
 */
cJSON *host_front_door_variables(const cJSON *front_door, const cJSON *registration, const cJSON *standard,
                                 cJSON **refusal);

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

/**
 * Whether environment, one host_application_environment answered for published, hands the application the front door's
 * placeholder, as it does to one without a login of its own.
 *
 * @implNote Read from what the launch decided and not decided once more, so the two never disagree.
 */
int host_is_handed_placeholder(const cJSON *environment, const cJSON *published, const cJSON *standard);

#endif
