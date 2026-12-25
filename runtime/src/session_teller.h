#ifndef RUNTIME_SESSION_TELLER_H
#define RUNTIME_SESSION_TELLER_H

#include "cJSON.h"

/**
 * @file
 * Where the scopes' `session` reaches the run of this process: a scope knows its plugin alone, and the run knows the
 * session, so the run says who tells of it.
 */

/**
 * [{id, state, reason}] of every plugin providing service, in the order session.h promises, state being a
 * runtime_session_state; NULL with *refusal set to {message, fix}, or with it NULL when memory runs out.
 */
typedef cJSON *(*runtime_session_tell)(const char *service, cJSON **refusal);

/** {ids: [id], unread?} of the session's plugins that are switched off, as session.h has it; NULL as runtime_session_tell. */
typedef cJSON *(*runtime_session_tell_switched_off)(cJSON **refusal);

/** {secret, earlier: [secret]} of the session (session_entry.h), for the front door that asks for it alone; NULL as runtime_session_tell. */
typedef cJSON *(*runtime_session_tell_entry)(const char *plugin, cJSON **refusal);

/** Has these three answer from now on, NULL for nobody; returns once no call into those before runs. */
void runtime_session_told_by(runtime_session_tell tell, runtime_session_tell_switched_off tell_switched_off,
                             runtime_session_tell_entry tell_entry);

/** What the one who tells answers; refused while there is nobody. */
cJSON *runtime_session_ask(const char *service, cJSON **refusal);
cJSON *runtime_session_ask_switched_off(cJSON **refusal);
cJSON *runtime_session_ask_entry(const char *plugin, cJSON **refusal);

#endif
