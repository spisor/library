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

/** Has tell answer from now on, NULL for nobody; returns once no call into the one before runs. */
void runtime_session_told_by(runtime_session_tell tell);

/** What the one who tells answers; refused while there is nobody. */
cJSON *runtime_session_ask(const char *service, cJSON **refusal);

#endif
