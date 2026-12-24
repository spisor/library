#ifndef HOST_SESSION_JOINING_H
#define HOST_SESSION_JOINING_H

#include "session_look.h"

/** @file Whether the front door that serves reached a layer, as one that is only ready is of no use to the application. */

/** What tells the run that wrote look's record from every other, 0 for none. */
double host_run_of(const runtime_layer_look *look);

/** Whether the ready front door last seen as front says that it goes on without the layer of language it did not reach. */
int host_is_unreached_by(const runtime_layer_look *front, const char *language);

/** Whether the front door is ready and it, or a layer beside it, is connected to layer, when anything is to be. */
int host_is_reached(const launch_session *session, const cJSON *wire, const cJSON *layer);

/** Whether the ready front door did not reach layer, or is still the one that was to give way for layer to join. */
int host_has_not_joined(const launch_session *session, const cJSON *wire, const cJSON *layer);

#endif
