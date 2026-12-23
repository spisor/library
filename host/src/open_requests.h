#ifndef HOST_OPEN_REQUESTS_H
#define HOST_OPEN_REQUESTS_H

#include "cJSON.h"

/**
 * @file
 * Who is connected over TCP to where a front door listens.
 *
 * @implNote A front door is a server of its plugin's own, which tells nobody what it is at, so the system is asked. A
 * connection an application keeps open between two requests counts too, so one may last longer than any answer.
 */

/**
 * {<address and port>: true} of everyone connected to where the process pid listens, a client that is done sending but
 * may still read included; NULL when the system does not tell or memory runs out.
 */
cJSON *host_connected_peers(double pid);

/** Whether anyone is connected to where pid listens, taken to be so when that is not known. */
int host_has_open_requests(double pid);

/**
 * The same, but for whoever has been connected for most milliseconds, counted from since at the earliest. *seen keeps
 * when each was first there, on runtime_clock_milliseconds, from one call to the next; NULL to begin with, and the
 * caller's to free. While it is not known who is connected, that counts as one of them.
 */
int host_has_young_requests(double pid, cJSON **seen, double since, double most);

#endif
