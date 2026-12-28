#ifndef RUNTIME_SESSION_LOOK_H
#define RUNTIME_SESSION_LOOK_H

#include <stddef.h>

#include "launch_session.h"
#include "layer_look.h"
#include "session_layers.h"
#include "session_wire.h"

/** @file How a launch finds the layers of its session, and what it tells the user of those that stay away. */

const char *runtime_layer_identity(const cJSON *layer);
runtime_session_place runtime_place_of_session(const launch_session *session);

/** Whether any other launch or application still running holds a layer of the session; -1 when memory runs out. */
int runtime_is_session_held_by_others(const launch_session *session);

/**
 * Whether any other window of the session is open, holding its layers or not, as one whose launcher gave up; -1 when
 * memory runs out. A session is begun anew only when none is. When that cannot be read one is taken to be, and the user
 * is told so once, with what to do.
 */
int runtime_is_open_elsewhere(const launch_session *session);

/**
 * Ends the process look found and waits until it is gone, when its start proves it to be that; 1 once it is gone. One
 * that nothing proves, or that got the id since, is let be.
 */
int runtime_end_looked_at(const runtime_layer_look *look);

/** The process of the layer last seen as look, whether or not it said lately that it runs. */
double runtime_process_of(const runtime_layer_look *look);

/** Whether the user is told of a layer that stays away or of one the session waits for. */
typedef enum layer_absence { ABSENT_FOR_GOOD, ABSENT_FOR_NOW } layer_absence;

/**
 * What the user is told of a session that goes on without language's layer, whose last record is record, NULL for none:
 * its plugins, and why, with the reason record names when it refused to serve; freed, NULL when memory runs out.
 */
char *runtime_absence_text(const launch_session *session, layer_absence absence, const char *language,
                           const cJSON *record,
                        const char *why);

/**
 * Says the parts to the session's caller as one line, what in them could move the cursor or break the line made
 * visible, as they can hold a plugin's own words, and keeps it: one from before the application runs for its launch
 * note (launch_note.h), with its line end, and those since for runtime_tell_again, as it may draw over both.
 */
void runtime_tell(const launch_session *session, const char *const *parts, size_t count);

/** Says and keeps parts as runtime_tell does, with fix, what the user can do about it, as one entry. */
void runtime_tell_with_fix(const launch_session *session, const char *const *parts, size_t count, const char *fix);

/** Says parts as runtime_tell does, but keeps them for no later: what is over once it was read. */
void runtime_tell_for_now(const launch_session *session, const char *const *parts, size_t count);

/**
 * Tells for now that layer, whose last record is record, is waited for while it leaves, and, unless the session is kept
 * for another's application, what Ctrl+C does: way_out.
 */
void runtime_tell_of_leaving(const launch_session *session, const cJSON *layer, const cJSON *record,
                             const char *way_out);

/**
 * Says once more, in order, what runtime_tell kept while the application ran, for a session whose is_told_again is set.
 */
void runtime_tell_again(const launch_session *session);

/** Says what the user was not yet told of the layers wire says stay away from the session. */
void runtime_say_what_is_away(launch_session *session, const cJSON *wire);

/** Says, for a window that opens, of each layer wire has started again why it is not there and when it is. */
void runtime_say_what_is_paused(launch_session *session, const cJSON *wire);

/**
 * Says which of the plugins runtime_say_what_is_paused said are missing the session has since, that they are
 * ready and only wait for the front door to be left alone, or that they could not join and when that is tried again.
 */
void runtime_say_what_is_back(launch_session *session, const cJSON *wire);

#endif
