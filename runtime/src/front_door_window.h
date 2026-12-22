#ifndef RUNTIME_FRONT_DOOR_WINDOW_H
#define RUNTIME_FRONT_DOOR_WINDOW_H

#include "cJSON.h"

/**
 * Sets *window to the smallest context window, in tokens, the front door serving at base_url lists for the model ids
 * of `mapped`, or to 0 when it lists none. `declared` is the standard's `application.proxy.modelVariables.window`: the
 * front door answers a GET of its `listing` path with {data: [{id, <member>}]}, `member` naming the window of each
 * model. A listing that cannot be read adds one line to `warnings`, and so does each model it holds no window for,
 * naming the declared `variable` the user can set instead.
 *
 * @implNote The front door is asked, never a catalog or the stored map: only the providers it holds know their models'
 * windows. It waits for a provider still listing its models as long as it does for any request.
 *
 * @return 1; 0 when memory runs out.
 */
int runtime_front_door_window(const char *base_url, const cJSON *declared, const cJSON *mapped, double *window,
                              cJSON *warnings);

#endif
