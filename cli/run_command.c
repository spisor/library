#include "cli/run_command.h"

#include "cli/npm_shim.h"
#include "cli/windows_command.h"

/** The start behind command where npm wrote it, NULL for any other, or with *out_of_memory set. */
static cJSON *start_behind(const char *command, const cJSON *arguments, const cJSON *environment, int *out_of_memory) {
#if defined(_WIN32)
    if (cli_needs_command_shell(command)) {
        return cli_npm_shim_start(command, arguments, environment, out_of_memory);
    }
#endif
    (void)command, (void)arguments, (void)environment, (void)out_of_memory;
    return NULL;
}

int cli_run_command(const char *command, const cJSON *arguments, const cJSON *environment, const cli_child_watch *watch,
                    int *exit_code, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *behind = start_behind(command, arguments, environment, &out_of_memory);
    const char *program = behind == NULL ? command : cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(behind, "executable"));
    const cJSON *handed = behind == NULL ? arguments : cJSON_GetObjectItemCaseSensitive(behind, "arguments");
    *refusal = NULL;
    int has_run = !out_of_memory && cli_run_child(program, handed, environment, NULL, watch, exit_code, refusal);
    cJSON_Delete(behind);
    return has_run;
}
