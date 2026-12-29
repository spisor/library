#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "allocation.h"
#include "application_run.h"
#include "command_caller.h"
#include "cli/terminal_question.h"
#include "host_commands.h"
#include "host_context.h"
#include "host_output.h"
#include "host_start.h"
#include "launch_environment.h"
#include "loader_start.h"
#include "on_path.h"
#include "own_run.h"
#include "paths.h"
#include "runtime/hosts.h"
#include "install_run.h"
#include "launch.h"
#include "layers_session.h"
#include "cli/stops.h"

/** The application's binary on the PATH, refused naming how to put it there. */
static char *application_binary(const host_context *context, const cJSON *standard, cJSON **refusal) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(standard, "application");
    const char *binary = host_text(application, "binary");
    const char *label = host_text(application, "label");
    char *found = NULL;
    spisor_on_path_status searched = binary == NULL ? SPISOR_ON_PATH_ABSENT
                                                     : spisor_find_on_path(RUNTIME_HOST_IS_WINDOWS, binary,
                                                                            context->environment, &found);
    if (searched == SPISOR_ON_PATH_ABSENT && binary != NULL) {
        label = label == NULL ? binary : label;
        const char *parts[5] = {"the ", label, " binary ", binary, " is not on the PATH"};
        size_t length = strlen(label) * 2 + strlen(binary) * 2 + 128;
        char *fix = spisor_memory_allocate(length);
        if (fix != NULL) {
            snprintf(fix, length, "install %s so %s is on the PATH, or run spisor-host update to install it",
                     label, binary);
        }
        *refusal = fix == NULL ? NULL : cli_refusal(parts, 5, fix);
        spisor_memory_release(fix);
    }
    return found;
}

static void hold_for_application(double pid, void *context) {
    runtime_hold_for_launched(context, pid);
}

static cJSON *application_arguments(int count, char **arguments) {
    cJSON *list = cJSON_CreateArray();
    for (int index = 0; list != NULL && index < count; index++) {
        if (!cJSON_AddItemToArray(list, cJSON_CreateString(arguments[index]))) {
            cJSON_Delete(list);
            return NULL;
        }
    }
    return list;
}

static int run_application(runtime_layers_session *session, const char *binary, const cJSON *arguments,
                           const cJSON *environment) {
    cJSON *refusal = NULL;
    cli_child_watch watch = {hold_for_application, session};
    int exit_code = 1;
    int ran = host_run_application(binary, arguments, environment, &watch, &exit_code, &refusal);
    return ran ? exit_code : cli_refuse_printably(refusal);
}

/** Runs the application in the open session, which is closed and freed then; its exit code. */
static int run_in_session(runtime_layers_session *session, const loader_start *loader, const char *binary,
                          const cJSON *arguments) {
    cJSON *refusal = NULL;
    launch_models models = {{NULL, NULL, NULL, NULL}, NULL, NULL, NULL, NULL, 1, 0};
    cJSON *environment = host_session_environment(session, loader, &models, &refusal);
    int code = environment == NULL ? cli_refuse_printably(refusal)
                                   : run_application(session, binary, arguments, environment);
    cli_take_stops();
    host_learn_sizes(&session->launch, loader, &models);
    host_end_launch_models(&models);
    runtime_free_layers_session(session);
    cli_give_stops_back();
    cJSON_Delete(environment);
    return code;
}

/** @implNote A stop that came as the session was open already ends the start too. */
static int run_held(const host_context *context, const char *loader_id, const loader_start *loader, const char *binary,
                    const cJSON *arguments) {
    runtime_layers_opening opening = {.caller = &host_command_caller, .environment = context->environment,
                                      .portable = context->portable, .state = context->state, .cache = context->cache,
                                      .loader_id = loader_id, .plugins = loader->plugins,
                                      .is_told_again = cli_error_is_terminal(), .is_watched_later = 1};
    runtime_layers_session *session = NULL;
    cJSON *refusal = NULL;
    cli_take_stops();
    runtime_layers_end end = runtime_open_layers(&opening, &session, &refusal);
    cli_give_stops_back();
    if (cli_stop_code() != 0) {
        runtime_free_layers_session(session);
        cJSON_Delete(refusal);
        return cli_stop_code();
    }
    return end == RUNTIME_LAYERS_OPENED ? run_in_session(session, loader, binary, arguments)
                                        : cli_refuse_printably(refusal);
}

static int launch_recorded(const host_context *context, const char *loader_id, int count, char **arguments) {
    loader_start loader;
    cJSON *refusal = NULL;
    char *binary = host_start_loader(context, &host_command_caller, loader_id, &loader, &refusal) ? application_binary(context,
                                                                                                 loader.standard,
        &refusal)
                                                                             : NULL;
    cJSON *passed = binary == NULL ? NULL : application_arguments(count, arguments);
    int code = passed == NULL ? cli_refuse_printably(refusal) : run_held(context, loader_id, &loader, binary, passed);
    cJSON_Delete(passed);
    spisor_memory_release(binary);
    host_finish_loader(&loader);
    return code;
}

/**
 * @implNote Recorded before anything of the installed set is read and only then compared with it, so an install either
 * sees this launch or is over before it: neither replaces a set the other half uses.
 */
int host_launch(const host_context *context, const char *loader_id, int count, char **arguments) {
    own_run run = {0};
    cJSON *refusal = NULL;
    host_start_own_run(&run, context, &host_command_caller, RUNTIME_ECOSYSTEM_HOST_ID);
    int code = host_is_own_run_current(&run, &refusal) ? launch_recorded(context, loader_id, count, arguments)
                                                       : cli_refuse_printably(refusal);
    host_finish_own_run(&run);
    return code;
}

/** @implNote Read by hand, never as options, since every argument after the loader id is the application's, flags and a leading -- included. */
int host_command_launch(int count, char **arguments) {
    if (count < 1 || arguments[0][0] == 0) {
        return cli_misuse("launch needs the loader id");
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? host_launch(&context, arguments[0], count - 1, arguments + 1)
                                                    : cli_refuse_printably(refusal);
    host_close_context(&context);
    return code;
}
