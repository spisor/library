#ifndef HOST_SESSION_REPAIR_H
#define HOST_SESSION_REPAIR_H

#include "launch_session.h"

/**
 * @file
 * Keeping a session whole while its windows are open. A layer that ended is started again beside the living session, and
 * only once it proved to last is the front door replaced, since a host program connects to each layer once. Each further
 * end waits longer to be started and to be relied on, and after RUNTIME_REPAIR_MOST_ENDS the layer stays away
 * (session_repairs.h). One whose callers all have other providers stays away at once, so that no answer of those is cut
 * short for it.
 */

/** How long the watch waits before it looks at the session again: less while a repair is under way. */
double host_watch_milliseconds(const launch_session *session);

/**
 * Looks at the session once and does what is due for its repair, telling the user what stays away. A front door that
 * cannot be kept running is written to stderr with why, and left until another launch repairs it.
 */
void host_watch_session(launch_session *session);

#endif
