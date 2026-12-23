#include "interface_run.h"

#include "host_child.h"
#include "host_output.h"
#include "interface_start.h"
#include "launch.h"
#include "terminal_state.h"

int host_run_interface(const host_context *context, const char *loader_id, const char *screen, int launches_without) {
    runtime_interface_request request = {loader_id, 0, screen};
    cJSON *refusal = NULL;
    int headless = 0;
    int exit_code = HOST_EXIT_DONE;
    cJSON *start = runtime_interface_start(context->environment, &request, &headless, &refusal);
    if (start == NULL && headless && launches_without) {
        cJSON_Delete(refusal);
        return host_launch(context, loader_id, 0, NULL);
    }
    host_terminal_state *terminal = host_keep_terminal();
    int ran = start != NULL &&
              host_run_child(host_text(start, "executable"), cJSON_GetObjectItemCaseSensitive(start, "arguments"),
                             cJSON_GetObjectItemCaseSensitive(start, "environment"), NULL, NULL, &exit_code, &refusal);
    host_restore_terminal(terminal);
    cJSON_Delete(start);
    if (!ran) {
        return host_refuse_printably(refusal);
    }
    return exit_code == RUNTIME_INTERFACE_START_EXIT ? host_launch(context, loader_id, 0, NULL) : exit_code;
}
