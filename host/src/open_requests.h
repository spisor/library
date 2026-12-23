#ifndef HOST_OPEN_REQUESTS_H
#define HOST_OPEN_REQUESTS_H

/**
 * Whether anyone is connected over TCP to where the process pid listens: 1, 0, or -1 when the system does not tell.
 *
 * @implNote A front door is a server of its plugin's own, which tells nobody what it is at, so the system is asked. A
 * connection an application keeps open between two requests counts too, so 1 may last longer than any answer.
 */
int host_has_open_requests(double pid);

#endif
