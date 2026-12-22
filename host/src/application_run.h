#ifndef HOST_APPLICATION_RUN_H
#define HOST_APPLICATION_RUN_H

#include "host_child.h"

/**
 * host_run_child for an application, which npm may have installed behind a batch file on Windows: the program such a
 * shim names is started itself, so no command shell cuts the command.
 */
int host_run_application(const char *binary, const cJSON *arguments, const cJSON *environment,
                         const host_child_watch *watch, int *exit_code, cJSON **refusal);

#endif
