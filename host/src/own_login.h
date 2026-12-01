#ifndef HOST_OWN_LOGIN_H
#define HOST_OWN_LOGIN_H

#include "cJSON.h"

/**
 * Whether an application started in `environment` has a login of its own, as `own_login`, its standard's
 * `application.proxy.ownLogin`, describes one: one of its `variables` holds more than space, `placeholder_variable`
 * holds more than space and, trimmed, not `token`, or its `stateFile` records an account: the file `name` in the
 * directory its `directoryVariable` names in `environment`, else in the user's home, whose `member` is neither absent,
 * null, false, 0 nor "". Sets *out_of_memory to 1 when memory runs out.
 */
int host_has_own_login(const cJSON *environment, const cJSON *own_login, const char *placeholder_variable,
                       const char *token, int *out_of_memory);

#endif
