#ifndef HOST_OWN_LOGIN_H
#define HOST_OWN_LOGIN_H

#include "cJSON.h"

/**
 * Whether an application started in `environment` has a login of its own, as `own_login`, its standard's
 * `application.proxy.ownLogin`, describes one: one of its `variables` holds more than space, `placeholder_variable`
 * holds more than space and, trimmed, not `token`, or its `stateFile` records an account: the file `name` in the
 * directory its `directoryVariable` names in `environment`, else in the user's home, whose `member` is neither absent,
 * null, false, 0 nor "". A key in the state file's `keyMember` is a login by itself. An account is none once the
 * application emptied its tokens, as it does when a renewal is refused: the `tokenFile`'s `member` is an object in which
 * each of `tokens` is "". That is the file `name` in the directory the first set one of `directoryVariables` names, else
 * in `directory` of the user's home. A file that is missing, cannot be read or says anything else leaves the account a
 * login, and it is not read on the systems `notOn` names, such as one whose keychain the application asks first. No token
 * is kept, published or logged. Sets *out_of_memory to 1 when memory runs out.
 */
int host_has_own_login(const cJSON *environment, const cJSON *own_login, const char *placeholder_variable,
                       const char *token, int *out_of_memory);

#endif
