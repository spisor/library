#ifndef RUNTIME_OVERTAKEN_COMMANDS_H
#define RUNTIME_OVERTAKEN_COMMANDS_H

#include "cJSON.h"

/**
 * Tells the names a host has from those another program answers first, such as one that wrote its file again after it
 * was moved aside: those leave the commands of registered, what hosts' register answered, for its refusedCommands. 0
 * when memory runs out.
 */
int runtime_leave_out_overtaken(const cJSON *environment, const char *state, cJSON *registered);

#endif
