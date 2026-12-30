#ifndef RUNTIME_LAYERS_LOOK_H
#define RUNTIME_LAYERS_LOOK_H

#include "cJSON.h"
#include "layers_session.h"

/** @file How a session of the `layers` service stands, read from what its layers and its loader's settings say now. */

/**
 * {layers: [{language, run}], plugins: [{id, standing, offers?}]}, a standing being a runtime_layers_standing and
 * offers left out for a plugin of which nothing is known; NULL when memory runs out.
 *
 * @implNote It takes no lock and reads of the session only what does not change while it is open, so neither a repair
 * nor the watch on its thread holds it up. What a repair took in since stands in the session's list (session_list.h).
 */
cJSON *runtime_look_at_layers(runtime_layers_session *session);

#endif
