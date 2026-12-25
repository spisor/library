#include "interface_run.h"

#include "cli/output.h"
#include "cli/child.h"
#include "host_output.h"
#include "interface_start.h"
#include "launch.h"
#include "cli/terminal_state.h"

int host_run_interface(const host_context *context, const char *loader_id, const char *screen, int launches_without) {
    runtime_interface_request request = {loader_id, screen};
    cJSON *refusal = NULL;
    int headless = 0;
    int exit_code = CLI_EXIT_DONE;
    cJSON *start = runtime_interface_start(context->environment, &request, &headless, &refusal);
    if (start == NULL && headless && launches_without) {
        cJSON_Delete(refusal);
        return host_launch(context, loader_id, 0, NULL);
    }
    cli_terminal_state *terminal = cli_keep_terminal();
    int ran = start != NULL &&
              cli_run_child(host_text(start, "executable"), cJSON_GetObjectItemCaseSensitive(start, "arguments"),
                             cJSON_GetObjectItemCaseSensitive(start, "environment"), NULL, NULL, &exit_code, &refusal);
    cli_restore_terminal(terminal);
    cJSON_Delete(start);
    if (!ran) {
        return cli_refuse_printably(refusal);
    }
    return exit_code == RUNTIME_INTERFACE_START_EXIT ? host_launch(context, loader_id, 0, NULL) : exit_code;
}
