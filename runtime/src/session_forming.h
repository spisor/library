#ifndef RUNTIME_SESSION_FORMING_H
#define RUNTIME_SESSION_FORMING_H

#include "launch_session.h"
#include "session_look.h"
#include "session_wire.h"
#include "spisor/lock.h"

/**
 * @file
 * Making a session whole: a launch joins every layer that runs, so none leaves for want of a holder, then keeps each
 * that still belongs to the session and starts the others, the front door first and each once the one before has
 * planned its run. A living front door is never replaced for a layer it was started without: that one is left out.
 */

/** Whether the session is being closed, which ends every wait of its watch. */
int runtime_is_stopping(launch_session *session);

/** What a launch or a repair may take in all: what one layer may take to be ready, for each of its layers. */
double runtime_forming_milliseconds(const launch_session *session);

/** Takes the loader's launch lock before deadline; NULL with *refusal set, or stopped or out of memory. */
spisor_lock *runtime_lock_session(launch_session *session, double deadline, cJSON **refusal);

/**
 * Makes holder a holder of each layer that runs, starting none; 0 with *refusal set or out of memory. One beside the
 * front door that cannot be held is taken for one that does not run, so its next start says why.
 */
int runtime_join_layers(launch_session *session, double holder, cJSON **refusal);

/** Holds layer, a new process taking the place of the one replaced, 0 for none; 0 as a hold refuses. */
int runtime_hold_layer(launch_session *session, const cJSON *layer, double replaced, cJSON **refusal);

/**
 * With the launch lock held and every layer that runs joined: takes what ended from the wire record, leaves out what
 * the session goes on without, and starts the rest, each once the one before has planned; 0 with *refusal set, or
 * stopped or out of memory.
 */
int runtime_form_layers(launch_session *session, double deadline, cJSON **refusal);

/**
 * runtime_form_layers beside a front door that was seen running, which is never started here.
 *
 * @implNote It can end since it was seen, and started again here that end would be counted by nobody, so one that ends
 * for ever would have no pause and not be given up. The next look at the session finds and counts it.
 */
int runtime_form_beside_front(launch_session *session, double deadline, cJSON **refusal);

/** Waits for every layer not left out to be ready: the front door's environment; NULL as runtime_form_layers. */
cJSON *runtime_await_session(launch_session *session, int warns, double deadline, cJSON **refusal);

/** Whether a layer but the front door ended by a run whose end wire has not noted; -1 when memory runs out. */
int runtime_has_new_end(const launch_session *session, const cJSON *wire);

/**
 * Whether the front door last seen as look is still starting and waits for a layer that ended, so it will refuse to
 * serve; -1 when memory runs out.
 */
int runtime_starts_in_vain(const launch_session *session, const cJSON *wire, const runtime_layer_look *look);

/**
 * Forms the session as a launch does, waiting for it whole; the front door's environment, NULL as runtime_form_layers.
 */
cJSON *runtime_launch_layers(launch_session *session, cJSON **refusal);

#endif
