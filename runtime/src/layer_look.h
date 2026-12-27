#ifndef RUNTIME_LAYER_LOOK_H
#define RUNTIME_LAYER_LOOK_H

#include "cJSON.h"

/** @file The one judgement of how a layer of a session stands, for whoever launches it and for what runs in it. */

/** How a look found a layer. */
typedef enum runtime_layer_life {
    /** None runs, and the last that did left no word of having failed. */
    LAYER_NONE,
    LAYER_STARTING,
    LAYER_READY,
    /** The last run refused to serve, or its process is gone though it never said it was leaving. */
    LAYER_ENDED,
    /** Its process runs but has not said so for longer than one that works would take. */
    LAYER_SILENT,
    /** A newer version runs it, so it is never replaced, ended or noted, and no session of this version is formed by it. */
    LAYER_NEWER
} runtime_layer_life;

/**
 * A layer as one look finds it: `pid`, the process running it, 0 for none; `record`, its last ready record; `started`,
 * the start that proves pid to be that process, NaN when none does; `since`, for one that is starting, the time of
 * runtime_clock_milliseconds it has been for, NaN when unknown; `is_last_started`, for one that is silent, whether none was
 * started for the layer since, which it would notice and leave; and `is_leaving`, for one that is silent, whether its
 * holders name nobody, as a layer has them do before its plugins end, so it may still be about that.
 */
typedef struct runtime_layer_look {
    runtime_layer_life life;
    double pid;
    cJSON *record;
    double started;
    double since;
    int is_last_started;
    int is_leaving;
} runtime_layer_look;

/** Looks at the layer of identity; 0 when memory runs out. Freed with runtime_end_look either way. */
int runtime_look_at_layer(const char *state, const char *identity, runtime_layer_look *look);
void runtime_end_look(runtime_layer_look *look);

/** Whether a layer that was looked at runs, and listens and connects where wire has the session's layers. */
int runtime_is_look_whole(const runtime_layer_look *look, const char *language, const cJSON *wire);

#endif
