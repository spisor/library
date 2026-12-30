#ifndef RUNTIME_OPEN_REQUESTS_H
#define RUNTIME_OPEN_REQUESTS_H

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
 * may still read included; NULL when the system does not tell, or with *out_of_memory set.
 */
cJSON *runtime_connected_peers(double pid, int *out_of_memory);

/** Adds peer to peers; 0 with *out_of_memory set. */
int runtime_add_peer(cJSON *peers, const char *peer, int *out_of_memory);

/** Whether anyone is connected to where pid listens, taken to be so when the system does not tell; -1 out of memory. */
int runtime_has_open_requests(double pid);

/**
 * The same, but for whoever has been connected for most milliseconds, counted from since at the earliest. *seen keeps
 * when each was first there, on runtime_clock_milliseconds, from one call to the next; NULL to begin with, and the
 * caller's to free. While it is not known who is connected, for want of memory too, that counts as one of them.
 */
int runtime_has_young_requests(double pid, cJSON **seen, double since, double most);

#endif
