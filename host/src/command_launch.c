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
#include "loader_layers.h"
#include "loader_start.h"
#include "on_path.h"
#include "own_run.h"
#include "paths.h"
#include "required_plugins.h"
#include "runtime/hosts.h"
#include "install_run.h"
#include "launch.h"
#include "launch_session.h"
#include "cli/stops.h"

/** What the launch keeps while the application runs: its session, and its own run, which it stamps. */
typedef struct launch_watch {
    launch_session *session;
    own_run *run;
} launch_watch;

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
    launch_watch *watched = context;
    host_hold_for_application(watched->session, pid);
    host_start_watching(watched->session);
}

static void stamp_run(void *context) {
    launch_watch *watched = context;
    host_stamp_own_run_when_due(watched->run);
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

static int run_application(launch_session *session, own_run *run, const char *binary, const cJSON *arguments,
                           const cJSON *environment) {
    cJSON *refusal = NULL;
    launch_watch watched = {session, run};
    cli_child_watch watch = {hold_for_application, run->record != NULL ? stamp_run : NULL,
                              HOST_OWN_RUN_LOOK_MILLISECONDS, &watched};
    int exit_code = 1;
    int ran = host_run_application(binary, arguments, environment, &watch, &exit_code, &refusal);
    return ran ? exit_code : cli_refuse_printably(refusal);
}

static int run_held(own_run *run, const char *loader_id, const loader_start *loader,
                    const cJSON *layers, const char *binary, const cJSON *arguments) {
    const host_context *context = run->context;
    cJSON *refusal = NULL;
    launch_session session = {.context = context, .loader_id = loader_id, .layers = layers,
                              .home = host_text(loader->registration, "home"), .holder = host_process_id(),
                              .own_run = run, .caller = &host_command_caller,
                              .is_told_again = cli_error_is_terminal()};
    cli_take_stops();
    int opened = host_open_session(&session, &refusal);
    cli_give_stops_back();
    int stopped = cli_stop_code();
    if (opened && stopped != 0) {
        host_close_session(&session);
    }
    if (stopped != 0) {
        cJSON_Delete(refusal);
        return stopped;
    }
    if (!opened) {
        return cli_refuse_printably(refusal);
    }
    launch_models models = {{NULL, NULL, NULL, NULL}, NULL, NULL, NULL, 1, 0};
    cJSON *environment = host_launch_environment(&session, loader, &models, &refusal);
    int code = environment == NULL ? cli_refuse_printably(refusal) : run_application(&session, run, binary, arguments,
                                                                                      environment);
    cli_take_stops();
    host_learn_sizes(&session, loader, &models);
    host_end_launch_models(&models);
    host_close_session(&session);
    cli_give_stops_back();
    cJSON_Delete(environment);
    return code;
}

static int launch_recorded(own_run *run, const char *loader_id, int count, char **arguments) {
    const host_context *context = run->context;
    loader_start loader;
    cJSON *refusal = NULL;
    char *binary = host_start_loader(context, &host_command_caller, loader_id, &loader, &refusal) ? application_binary(context,
                                                                                                 loader.standard,
        &refusal)
                                                                             : NULL;
    int required = binary != NULL && runtime_check_required_plugins(context->cache, context->portable, loader_id,
                                                                    host_text(loader.registration, "home"),
                                                                    loader.standard, &refusal);
    cJSON *layers = required ? host_loader_layers(context, &host_command_caller, loader_id, &loader, &refusal) : NULL;
    cJSON *passed = layers == NULL ? NULL : application_arguments(count, arguments);
    int code = passed == NULL ? cli_refuse_printably(refusal) : run_held(run, loader_id, &loader, layers, binary,
                                                                          passed);
    cJSON_Delete(passed);
    cJSON_Delete(layers);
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
    int code = host_is_own_run_current(&run, &refusal) ? launch_recorded(&run, loader_id, count, arguments)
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
