#ifndef HOST_OPENING_STOP_H
#define HOST_OPENING_STOP_H

/**
 * @file
 * Ctrl+C, a closed terminal and a request to end while a launch still waits for its layers. The launch is told instead of
 * being ended by them, so it leaves no layer behind.
 */

/** Takes those from now on; ones this process was started to ignore stay ignored. */
void host_take_stops(void);

/** Has a write that nobody reads any more fail rather than end this process; what it starts is as before. */
void host_outlive_readers(void);

/** Asks for a stop as they do, from any thread. */
void host_ask_to_stop(void);

/** The code a launch asked to stop exits with, 0 while nobody asked. */
int host_stop_code(void);

/** Has them end this process again as before. */
void host_give_stops_back(void);

#endif
