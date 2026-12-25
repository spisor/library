#ifndef HOST_SESSION_HANGING_H
#define HOST_SESSION_HANGING_H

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
int host_is_late(const launch_session *session, const runtime_layer_look *look);

/** Whether it has been starting for so long that one that waits for it goes on without it when it can. */
int host_is_overdue(const launch_session *session, const runtime_layer_look *look);

/** Whether it has been starting for so long that it is taken to be stuck, and ended. */
int host_is_stuck(const launch_session *session, const runtime_layer_look *look);

/**
 * Ends the layer last seen as look, answering whether its process is known to run on all the same and to be ended again;
 * not for ever, so that one nobody can end is given up as any other.
 */
int host_outlives_end(const launch_session *session, const runtime_layer_look *look);

/** "was not ready within <n> seconds" of the longer time for one that is stuck, else of the shorter one, into text. */
void host_describe_lateness(int is_stuck, char *text, size_t capacity);

/**
 * Ends every layer that is still starting, or has long not said that it runs, in a session nobody is in, with its record
 * and what it listened at by wire, as neither would notice that nobody holds it. So it leaves no end to be noted, which
 * would say nothing of it; 0 when memory runs out. One that another was started for since notices that and
 * leaves, or is ended by the next launch when it hangs. One that is leaving is ended only once this launch has known it to
 * for longer than its plugins may take to end, as ending it sooner would lose what they were writing.
 */
int host_end_starting(const launch_session *session, const cJSON *wire);

/** What the plugins of a layer that leaves may take to end, as long as a run waits for the one it takes the place of. */
#define HOST_LEAVING_MILLISECONDS 10000

/** What a user waits before being told what for, as nobody notices a shorter wait. */
#define HOST_SILENT_WAIT_MILLISECONDS 1000

/**
 * Whether the layer last seen as look is leaving, its plugins still ending or hanging, and is to be given more time for that:
 * as long as a run gives the one it takes the place of, counted from when this launch first asked. 0 for any other layer.
 */
int host_is_to_leave_in_peace(const launch_session *session, const runtime_layer_look *look);

/**
 * Tells the user which layers are being waited for while they leave, once that took HOST_SILENT_WAIT_MILLISECONDS from
 * since, on runtime_clock_milliseconds, and what Ctrl+C does meanwhile: way_out. Asked at every look; told, an empty
 * object before the first, keeps a layer from being told of again.
 */
void host_tell_who_leaves(const launch_session *session, double since, const char *way_out, cJSON *told);

/**
 * host_end_starting once this launch released what it held, unless another window is in the session. Takes longer only
 * while a layer is leaving, which is given its time first, unless the user stops that: it is then left to end by itself, and
 * to the next launch when it hangs.
 */
void host_end_unready(launch_session *session);

#endif
