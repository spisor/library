#ifndef RUNTIME_STARTING_LAYERS_H
#define RUNTIME_STARTING_LAYERS_H

#include "session_caller.h"

/**
 * The layers of a session of loader_id in the order to start them, the front door's first: an array of {runtime,
 * hostId, executable, arguments, environment, plugins: {id: true}}, one beside the front door that cannot be started as
 * {language, hostId, plugins, refused, fix}. NULL with *refusal set, or with it NULL when memory runs out.
 */
cJSON *runtime_session_layers(const runtime_launch_place *place, const char *loader_id, cJSON **refusal);

/**
 * The start of each layer the plugins of the loader registration records run in, as runtime_session_layers answers
 * them, none for a loader without plugins; NULL with *refusal set when a layer of a loader with required plugins cannot
 * be started, before anything is. One without them has why said to caller, and no layer.
 */
cJSON *runtime_layers_to_start(const runtime_launch_place *place, const runtime_caller *caller, const char *loader_id,
                          const cJSON *registration, const cJSON *plugins, cJSON **refusal);

#endif
