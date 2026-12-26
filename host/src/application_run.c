#include "application_run.h"

#include "host_service.h"
#include "cli/npm_shim.h"
#include "paths.h"
#include "cli/windows_command.h"

int host_run_application(const char *binary, const cJSON *arguments, const cJSON *environment,
                         const cli_child_watch *watch, int *exit_code, cJSON **refusal) {
    int out_of_memory = 0;
    int may_be_shim = RUNTIME_HOST_IS_WINDOWS && cli_needs_command_shell(binary);
    cJSON *start = may_be_shim ? cli_npm_shim_start(binary, arguments, environment, &out_of_memory) : NULL;
    const char *program = start == NULL ? binary : host_text(start, "executable");
    const cJSON *passed = start == NULL ? arguments : cJSON_GetObjectItemCaseSensitive(start, "arguments");
    *refusal = NULL;
    int ran = !out_of_memory && cli_run_child(program, passed, environment, NULL, watch, exit_code, refusal);
    cJSON_Delete(start);
    return ran;
}
