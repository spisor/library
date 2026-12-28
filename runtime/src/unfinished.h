#ifndef RUNTIME_UNFINISHED_H
#define RUNTIME_UNFINISHED_H

#include "cJSON.h"
#include "hosts_lock.h"

/**
 * @file
 * What the set in use keeps as `unfinished`: the parts of the install that wrote it which are still to be done, so that
 * whatever starts next does them, without the network:
 *
 *     {sources: [<source>], enable: [<plugin id>], ownHost: true, javascript?: <the runtime found>,
 *      loaders: [{id, application}], background: [{id, start?}], nativeHosts: [{id}],
 *      applications: [<the report's row>], approvedCommands?: [<name>]}
 *
 * `ownHost` is spisor-host's own registration and references. The last two are no parts but what the hosts register
 * with, and stay until the last of them is out.
 *
 * @implNote Several finish at the same moment, so each takes out only what it did, under the registry lock and from the
 * set as it is by then.
 */

#define RUNTIME_UNFINISHED "unfinished"
#define RUNTIME_UNFINISHED_OWN_HOST "ownHost"
#define RUNTIME_UNFINISHED_LOADERS "loaders"
#define RUNTIME_UNFINISHED_BACKGROUND "background"
#define RUNTIME_UNFINISHED_NATIVE_HOSTS "nativeHosts"

/** Takes part out of set, once done; what is then left holding nothing goes with it. */
void runtime_take_out_part(cJSON *set, const char *part);

/**
 * Takes the rows of done, {loaders, background, nativeHosts}, out of set, which were done for the versions `acted_on`
 * holds. A loader or background host done for another version than set holds by now is put back in instead, since it
 * may have replaced what somebody did for this one; a native host is refused before it can. 0 when memory runs out, set
 * then to be discarded.
 */
int runtime_take_out_done(cJSON *set, const cJSON *acted_on, const cJSON *done);

/** Whether set says that the host id is still to be registered. */
int runtime_is_host_unfinished(const cJSON *set, const char *id);

/**
 * Takes the row of the native host id out of the set in use; 1 also with nothing to take out. 0 with *refusal set, or
 * with it NULL when memory runs out. The caller holds runtime_hosts_lock and knows its version to be the one in use.
 */
int runtime_finish_native_row_held(const char *cache, const char *id, cJSON **refusal);

/**
 * Puts the row of the native host id into the set in use when it is not there, once condition is met under
 * runtime_hosts_lock, which it takes itself: 1; 0 with *refusal set, or with it NULL when memory runs out.
 *
 * @implNote No install put it there for a host that registers at a start of its own, as once its application came
 * later. Without the row a stop before its entry stands would leave a host that is registered, without an entry and
 * with nothing that says so.
 */
int runtime_note_native_row(const char *state, const char *cache, const char *id,
                            const runtime_lock_condition *condition, cJSON **refusal);

/** The command names the user agreed to take over in the install still unfinished, borrowed from set; NULL for none. */
const cJSON *runtime_unfinished_approvals(const cJSON *set);

#endif
