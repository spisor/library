#ifndef CLI_STOPS_H
#define CLI_STOPS_H

/**
 * @file
 * Ctrl+C, a closed terminal and a request to end while this program still has something to put away. It is told instead of
 * being ended by them.
 */

/** Takes those from now on; ones this process was started to ignore stay ignored. */
void cli_take_stops(void);

/** Has a write that nobody reads any more fail rather than end this process; what it starts is as before. */
void cli_outlive_readers(void);

/** Asks for a stop as they do, from any thread. */
void cli_ask_to_stop(void);

/** The code a program asked to stop exits with, 0 while nobody asked. */
int cli_stop_code(void);

/** Has them end this process again as before. */
void cli_give_stops_back(void);

#endif
