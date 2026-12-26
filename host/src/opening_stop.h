#ifndef HOST_OPENING_STOP_H
#define HOST_OPENING_STOP_H

/**
 * @file
 * What ends the waits of a session early: a stop cli/stops.h takes ends each of them, and a session nobody needs any
 * more only what is waited for to open it.
 */

/** What a wait is for: that the session opens and is held, or that a layer nobody holds ends its plugins. */
typedef enum host_wait { HOST_WAIT_OPENING, HOST_WAIT_LEAVING } host_wait;

/** Says from any thread that nobody needs the session any more. It asks for no stop, so what leaves keeps its time. */
void host_call_off_opening(void);

/** Whether a wait is to be given up: each once a stop was asked for, that for the opening also once it was called off. */
int host_asks_to_stop(host_wait wait);

#endif
