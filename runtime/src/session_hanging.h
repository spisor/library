#ifndef RUNTIME_SESSION_HANGING_H
#define RUNTIME_SESSION_HANGING_H

#include "processes_ready.h"
#include "session_look.h"

/**
 * @file
 * A layer that takes long to get ready: how long a window waits for it, how long it is given at all, and that none is
 * left behind. One stuck in its own plugin neither says what is wrong nor notices that nobody holds it.
 */

/**
 * Whether the layer last seen as look has been starting for longer than a window waits for it, counted from its own
 * start, so that several are waited for at once. It goes on starting and comes in once it is ready. Never asked of the
 * front door, which waits for the others.
 */
int runtime_is_late(const launch_session *session, const runtime_layer_look *look);

/** Whether it has been starting for so long that one that waits for it goes on without it when it can. */
int runtime_is_overdue(const launch_session *session, const runtime_layer_look *look);

/** Whether it has been starting for so long that it is taken to be stuck, and ended. */
int runtime_is_stuck(const launch_session *session, const runtime_layer_look *look);

/**
 * Ends the layer last seen as look, answering whether its process is known to run on all the same and to be ended
 * again; not for ever, so that one nobody can end is given up as any other.
 */
int runtime_outlives_end(const launch_session *session, const runtime_layer_look *look);

/** "was not ready within <n> seconds" of the longer time for one that is stuck, else of the shorter one, into text. */
void runtime_describe_lateness(int is_stuck, char *text, size_t capacity);

/**
 * Ends every layer that is still starting, or has long not said that it runs, in a session nobody is in, with its
 * record and what it listened at by wire, as neither would notice that nobody holds it. So it leaves no end to be
 * noted, which would say nothing of it; 0 when memory runs out. One that another was started for since notices that and
 * leaves, or is ended by the next launch when it hangs. One that is leaving is ended only once this launch has known it
 * to for longer than its plugins may take to end, as ending it sooner would lose what they were writing.
 */
int runtime_end_starting(const launch_session *session, const cJSON *wire);

/** What a user waits before being told what for, as nobody notices a shorter wait. */
#define RUNTIME_SILENT_WAIT_MILLISECONDS 1000

/**
 * Whether the layer last seen as look is leaving, its plugins still ending or hanging, and is to be given more time for
 * that: as long as a run gives the one it takes the place of, counted from when this launch first asked. 0 for any
 * other layer.
 */
int runtime_is_to_leave_in_peace(const launch_session *session, const runtime_layer_look *look);

/**
 * Tells the user which layers are being waited for while they leave, once that took RUNTIME_SILENT_WAIT_MILLISECONDS
 * from since, on runtime_clock_milliseconds, and what Ctrl+C does meanwhile: way_out. Asked at every look; told, an
 * empty object before the first, keeps a layer from being told of again.
 */
void runtime_tell_who_leaves(const launch_session *session, double since, const char *way_out, cJSON *told);

/**
 * runtime_end_starting once this launch released what it held, unless another window is in the session. Takes longer
 * only while a layer is leaving, which is given its time first, unless the user stops that: it is then left to end by
 * itself, as one is that begins to leave later (host_run_leaving.h).
 */
void runtime_end_unready(launch_session *session);

#endif
