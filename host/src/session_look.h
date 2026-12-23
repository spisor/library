#ifndef HOST_SESSION_LOOK_H
#define HOST_SESSION_LOOK_H

#include <stddef.h>

#include "launch_session.h"
#include "session_layers.h"
#include "session_wire.h"

/** @file How a launch finds the layers of its session, and what it tells the user of those that stay away. */

const char *host_layer_identity(const cJSON *layer);
runtime_session_place host_session_place(const launch_session *session);

/** How a look found a layer. */
typedef enum layer_life {
    /** None runs, and the last that did left no word of having failed. */
    LAYER_NONE,
    LAYER_STARTING,
    LAYER_READY,
    /** The last run refused to serve, or its process is gone though it never said it was leaving. */
    LAYER_ENDED,
    /** Its process runs but has not said so for longer than one that works would take. */
    LAYER_SILENT
} layer_life;

/**
 * A layer as one look finds it: `pid`, the process running it, 0 for none; `record`, its last ready record; `started`,
 * the start that proves pid to be that process, NaN when none does; `since`, for one that is starting, the time of
 * runtime_now_milliseconds it has been for, NaN when unknown.
 */
typedef struct layer_look {
    layer_life life;
    double pid;
    cJSON *record;
    double started;
    double since;
} layer_look;

/** Looks at the layer of identity; 0 when memory runs out. Freed with host_end_look either way. */
int host_look_at_layer(const launch_session *session, const char *identity, layer_look *look);
void host_end_look(layer_look *look);

/** Whether any other launch or application still running holds a layer of the session; -1 when memory runs out. */
int host_is_held_by_others(const launch_session *session);

/**
 * Whether any other window of the session is open, holding its layers or not, as one whose launcher gave up; -1 when
 * memory runs out. A session is begun anew only when none is. When that cannot be read one is taken to be, and the user
 * is told so once, with what to do.
 */
int host_is_open_elsewhere(const launch_session *session);

/** Whether a layer that was looked at runs, and listens and connects where wire has the session's layers. */
int host_is_look_whole(const layer_look *look, const char *language, const cJSON *wire);

/**
 * Ends the process look found and waits until it is gone, when its start proves it to be that; 1 once it is gone. One
 * that nothing proves, or that got the id since, is let be.
 */
int host_end_looked_at(const layer_look *look);

/** Whether the user is told of a layer that stays away or of one the session waits for. */
typedef enum layer_absence { ABSENT_FOR_GOOD, ABSENT_FOR_NOW } layer_absence;

/**
 * What the user is told of a session that goes on without language's layer, whose last record is record, NULL for none:
 * its plugins, and why, with the reason record names when it refused to serve; freed, NULL when memory runs out.
 */
char *host_absence_text(const launch_session *session, layer_absence absence, const char *language, const cJSON *record,
                        const char *why);

/**
 * Writes the parts one after another to stderr, and keeps them: those before the application runs for its launch note
 * (launch_note.h), and those since for host_tell_again, as it may draw over both.
 */
void host_tell(const launch_session *session, const char *const *parts, size_t count);

/** Writes to stderr once more, in order, what host_tell kept, when that is a terminal the application drew on. */
void host_tell_again(const launch_session *session);

/** Writes to stderr what the user was not yet told of the layers wire says stay away from the session. */
void host_say_what_is_away(launch_session *session, const cJSON *wire);

/** Writes to stderr, for a window that opens, of each layer wire has started again why it is not there and when it is. */
void host_say_what_is_paused(launch_session *session, const cJSON *wire);

/**
 * Writes to stderr which of the plugins host_say_what_is_paused said are missing the session has since, that they are
 * ready and only wait for the front door to be left alone, or that they could not join and when that is tried again.
 */
void host_say_what_is_back(launch_session *session, const cJSON *wire);

#endif
