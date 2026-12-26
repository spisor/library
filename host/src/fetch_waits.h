#ifndef HOST_FETCH_WAITS_H
#define HOST_FETCH_WAITS_H

/** Has every wait for a server that fails said on standard error from now on, so that nobody thinks a command hangs. */
void host_say_fetch_waits(void);

#endif
