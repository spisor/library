#ifndef CLI_RUN_COMMAND_H
#define CLI_RUN_COMMAND_H

#include "cli/child.h"

/**
 * cli_run_child of command, the absolute path of what the user types, with this process's own standard input. On Windows
 * it is refused as one that is not there also where the command shell would be asked for it.
 *
 * @implNote npm puts a batch file on the PATH of Windows. The program it names is started itself, since the command shell
 * cuts an argument at a line break and runs what stands behind an &. After Ctrl+C in any other batch file the command
 * shell itself asks in the terminal whether to end it, and this waits until the user answered.
 */
int cli_run_command(const char *command, const cJSON *arguments, const cJSON *environment, const cli_child_watch *watch,
                    int *exit_code, cJSON **refusal);

#endif
