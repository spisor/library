#ifndef HOST_OPENING_STOP_H
#define HOST_OPENING_STOP_H

/**
 * @file
 * Ctrl+C, a closed terminal and a request to end while a launch still waits for its layers. The launch is told instead of
 * being ended by them, so it leaves no layer behind. The same for a session nobody needs any more, which ends only what
 * is waited for to open it.
 */

/** What a wait is for: that the session opens and is held, or that a layer nobody holds ends its plugins. */
typedef enum host_wait { HOST_WAIT_OPENING, HOST_WAIT_LEAVING } host_wait;

/** Takes those from now on; ones this process was started to ignore stay ignored. */
void host_take_stops(void);

/** Has a write that nobody reads any more fail rather than end this process; what it starts is as before. */
void host_outlive_readers(void);

/** Says from any thread that nobody needs the session any more. It asks for no stop, so what leaves keeps its time. */
void host_call_off_opening(void);

/** Whether a wait is to be given up: each once a stop was asked for, that for the opening also once it was called off. */
int host_asks_to_stop(host_wait wait);

/** The code a launch asked to stop exits with, 0 while nobody asked. */
int host_stop_code(void);

/** Has them end this process again as before. */
void host_give_stops_back(void);

#endif
