#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "cli/child.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "host_references.h"
#include "host_service.h"
#include "interface_run.h"
#include "interface_start.h"
#include "cli/terminal_question.h"

#define UI_USAGE "ui takes at most a loader id"
#define NO_TERMINAL_FIX "run the command again in a terminal"

static int names_loader(const char *word) {
    return strncmp(word, "--", 2) != 0 && runtime_is_plain_host_id(word);
}

/** Runs spisor-host's own interface in this terminal, in this process's place, answering its exit code. */
static int run_own_interface(const host_context *context) {
    runtime_interface_request asked = {NULL, NULL};
    cJSON *refusal = NULL;
    cJSON *start = runtime_interface_start(context->environment, &asked, NULL, &refusal);
    if (start != NULL) {
        refusal = cli_replace_process(host_text(start, "executable"),
                                       cJSON_GetObjectItemCaseSensitive(start, "arguments"), NULL);
    }
    cJSON_Delete(start);
    return cli_refuse(refusal);
}

static int refuse_without_a_terminal(void) {
    const char *message = "the interface needs a terminal to be shown in";
    return cli_refuse(cli_refusal(&message, 1, NO_TERMINAL_FIX));
}

int host_command_ui(int count, char **arguments) {
    if (count > 1 || (count == 1 && !names_loader(arguments[0]))) {
        return cli_misuse(UI_USAGE);
    }
    if (!cli_terminal_attached()) {
        return refuse_without_a_terminal();
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = !host_open_context(&context, &refusal) ? cli_refuse(refusal)
               : count == 1                           ? host_run_interface(&context, arguments[0], NULL, 0)
                                                      : run_own_interface(&context);
    host_close_context(&context);
    return code;
}
