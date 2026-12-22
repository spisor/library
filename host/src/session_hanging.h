#ifndef HOST_SESSION_HANGING_H
#define HOST_SESSION_HANGING_H

#include "session_look.h"

/**
 * @file
 * A layer that runs but does not get ready: how long it is waited for, and that none is left behind. It is stuck in its
 * own plugin, so it neither says what is wrong nor notices that nobody holds it.
 */

/**
 * Whether the layer last seen as look has been starting for longer than a launch waits for it, counted from its own
 * start, so that several hang beside each other. Never asked of the front door, which waits for the others.
 */
int host_is_hanging(const launch_session *session, const cJSON *layer, const layer_look *look);

/** How long a layer started again after ends ends may take: longer each time, so one that is only slow gets there. */
double host_restart_allowance(int ends);

/**
 * Ends the process of the layer last seen as look and waits until it is gone, proven by when it started: as its ready
 * record names it, or as this launch noted when it started it; 1 once that process is gone.
 */
int host_end_layer(const launch_session *session, const cJSON *layer, const layer_look *look);

/** Ends every hanging layer beside the front door, but one that another window is starting again; 0 out of memory. */
int host_end_hanging(const launch_session *session, const cJSON *wire);

/** Ends every layer that is still starting and that nobody holds, and what it listened at, once this launch released its own. */
void host_end_unready(launch_session *session);

#endif
