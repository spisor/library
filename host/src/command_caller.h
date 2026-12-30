#ifndef HOST_COMMAND_CALLER_H
#define HOST_COMMAND_CALLER_H

#include "session_caller.h"

/** The caller a command is: it writes each entry to stderr, and every wait ends once a stop was asked for (cli/stops.h). */
extern const runtime_caller host_command_caller;

/** Writes line to stderr, and fix unless it is NULL as a line of its own after it, for a command; context is not read. */
void host_write_entry(void *context, const char *line, const char *fix, int is_passing);

#endif
