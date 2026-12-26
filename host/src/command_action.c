#include "cli/output.h"
#include "cli/words.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_definition.h"
#include "host_start.h"
#include "program/action.h"

static int records_start(void *context, const char *host_id) {
    cJSON *refusal = NULL;
    cJSON *registration = host_registration(context, host_id, &refusal);
    int is_recorded = registration == NULL || cJSON_HasObjectItem(registration, "start");
    cJSON_Delete(registration);
    cJSON_Delete(refusal);
    return is_recorded;
}

static cJSON *recorded_start(void *context, const char *host_id, const char *const *arguments, size_t count,
                             cJSON **refusal) {
    return host_start_of(context, host_id, arguments, count, refusal);
}

static int run_in_context(const program_action *action) {
    host_context context;
    cJSON *refusal = NULL;
    int code;
    if (host_open_context(&context, &refusal)) {
        const program_action_caller caller = {context.environment, context.state, runtime_hosts_definition_of(),
                                              &context,            records_start, recorded_start};
        code = program_run_action(&caller, action);
    } else {
        code = cli_refuse(refusal);
    }
    host_close_context(&context);
    return code;
}

int host_command_action(int count, char **arguments) {
    program_action action;
    int code = program_read_action(&action, NULL, count, arguments);
    if (code == CLI_EXIT_DONE) {
        code = run_in_context(&action);
    }
    program_free_action(&action);
    return code;
}
