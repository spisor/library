#ifndef HOST_COMMAND_CALLER_H
#define HOST_COMMAND_CALLER_H

#include "session_caller.h"

/** The caller a command is: it writes each line to stderr, and every wait ends once a stop was asked for (cli/stops.h). */
extern const host_caller host_command_caller;

/** Writes line and its end to stderr, the say of a command; context is not read. */
void host_write_line(void *context, const char *line);

#endif
