#ifndef RUNTIME_FRONT_DOOR_WINDOW_H
#define RUNTIME_FRONT_DOOR_WINDOW_H

#include "cJSON.h"

/** The mapped model with the smallest window: its id, borrowed from the mapped ones, its window and its output limit, 0 for none. */
typedef struct runtime_smallest_model {
    const char *id;
    double window;
    double output;
} runtime_smallest_model;

/**
 * Sets *smallest to the model with the smallest context window, in tokens, the front door serving at base_url lists
 * among the ids of `mapped`, empty only when none is mapped. `declared` is the standard's
 * `application.proxy.modelVariables.window`: the front door answers a GET of its `listing` path with
 * {data: [{id, <member>}]}, `member` naming the window of each model and `output.member` its output limit. A model it
 * holds no window for, or 0, counts with the declared `assumed` one and adds one line to `warnings`, which names it, that
 * number and where to state the real one, in the words of `stateAs`, or the declared `variable`. When the listing cannot
 * be read every model counts so, with one line for all.
 *
 * @implNote The front door is asked, never a catalog or the stored map: only the providers it holds know their models'
 * windows. It waits for a provider still listing its models as long as it does for any request.
 *
 * @return 1; 0 when memory runs out.
 */
int runtime_front_door_window(const char *base_url, const cJSON *declared, const cJSON *mapped,
                              runtime_smallest_model *smallest, cJSON *warnings);

#endif
