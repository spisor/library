#ifndef RUNTIME_LOOPBACK_PORT_H
#define RUNTIME_LOOPBACK_PORT_H

/** Whether a program can listen on port of 127.0.0.1 now. */
int runtime_is_port_free(int port);

/** A port of 127.0.0.1 a program can listen on now, one of the next after port where one is free; 0 for none. */
int runtime_free_port_after(int port);

#endif
