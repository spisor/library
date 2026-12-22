#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_child.h"
#include "allocation.h"
#include "host_commands.h"
#include "front_door_models.h"
#include "host_context.h"
#include "host_output.h"
#include "host_start.h"
#include "loader_start.h"
#include "on_path.h"
#include "own_run.h"
#include "paths.h"
#include "required_plugins.h"
#include "runtime/hosts.h"
#include "launch_session.h"
#include "session_ready.h"
#include "session_variables.h"

/** What the launch keeps while the application runs: its session, and its own run, which it stamps. */
typedef struct launch_watch {
    launch_session *session;
    own_run run;
} launch_watch;

/** The application's binary on the PATH, refused naming how to put it there. */
static char *application_binary(const host_context *context, const cJSON *standard, cJSON **refusal) {
    const cJSON *application = cJSON_GetObjectItemCaseSensitive(standard, "application");
    const char *binary = host_text(application, "binary");
    const char *label = host_text(application, "label");
    char *found = NULL;
    runtime_on_path_status searched = binary == NULL ? RUNTIME_ON_PATH_ABSENT
                                                     : runtime_find_on_path(RUNTIME_HOST_IS_WINDOWS, binary,
                                                                            context->environment, &found);
    if (searched == RUNTIME_ON_PATH_ABSENT && binary != NULL) {
        label = label == NULL ? binary : label;
        const char *parts[5] = {"the ", label, " binary ", binary, " is not on the PATH"};
        size_t length = strlen(label) * 2 + strlen(binary) * 2 + 128;
        char *fix = spisor_memory_allocate(length);
        if (fix != NULL) {
            snprintf(fix, length, "install %s so %s is on the PATH, or run spisor-host install --catalog <path or url> to install it",
                     label, binary);
        }
        *refusal = fix == NULL ? NULL : host_refusal_of(parts, 5, fix);
        spisor_memory_release(fix);
    }
    return found;
}

static cJSON *serving_layers(const host_context *context, const char *loader_id, cJSON **refusal) {
    return host_layer_starts(context, loader_id, RUNTIME_HOSTS_LAYER_SERVE, NULL, NULL, NULL, NULL, refusal);
}

/**
 * The starts of the loader's layers, or an empty array after writing to stderr why they cannot be started; NULL when
 * memory runs out.
 *
 * @implNote Never refuses the launch (RULES section 2): the application runs without its plugins rather
 * than not at all, and the next launch tries again.
 */
static cJSON *layers_or_report(const host_context *context, const char *loader_id) {
    cJSON *refusal = NULL;
    cJSON *layers = serving_layers(context, loader_id, &refusal);
    if (layers == NULL && refusal != NULL) {
        host_write(1, "spisor could not start the session host of ");
        host_write(1, loader_id);
        host_write(1, ", so the application runs without its plugins: ");
        host_print_refusal(refusal);
        layers = cJSON_CreateArray();
    }
    cJSON_Delete(refusal);
    return layers;
}

/** The starts of the layers of a loader that requires plugins, which cannot run without them; NULL with *refusal set. */
static cJSON *layers_or_refuse(const host_context *context, const char *loader_id, cJSON **refusal) {
    cJSON *layers = serving_layers(context, loader_id, refusal);
    if (layers == NULL && *refusal != NULL) {
        const char *message = host_text(*refusal, "message");
        const char *fix = host_text(*refusal, "fix");
        const char *parts[4] = {"spisor could not start the session host of ", loader_id,
                                ", which runs the plugins it requires: ", message == NULL ? "" : message};
        cJSON *explained = host_refusal_of(parts, 4, fix == NULL ? HOST_REINSTALL_FIX : fix);
        cJSON_Delete(*refusal);
        *refusal = explained;
    }
    return layers;
}

static int requires_plugins(const loader_start *loader) {
    return cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(loader->standard, "plugins")) > 0;
}

/** The layers the loader's plugins run in, which a loader with required plugins cannot do without; NULL with *refusal set. */
static cJSON *layers_of(const host_context *context, const char *loader_id, const loader_start *loader,
                        cJSON **refusal) {
    if (requires_plugins(loader)) {
        return layers_or_refuse(context, loader_id, refusal);
    }
    return cJSON_GetArraySize(loader->plugins) > 0 ? layers_or_report(context, loader_id) : cJSON_CreateArray();
}

/** Adds each layer's start to starts under the identity hosts' layer_start answered for it; 0 when memory runs out. */
static int add_layer_starts(cJSON *starts, const cJSON *layers) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, layers) {
        cJSON *start = cJSON_Duplicate(layer, 1);
        cJSON_DeleteItemFromObjectCaseSensitive(start, "language");
        cJSON_DeleteItemFromObjectCaseSensitive(start, "hostId");
        if (start == NULL || !cJSON_AddItemToObject(starts, host_text(layer, "hostId"), start)) {
            cJSON_Delete(start);
            return 0;
        }
    }
    return 1;
}

/**
 * {host id: start} for every background host the loader's host.json names, then for each layer its plugins run in,
 * under that layer's identity; NULL with *refusal set when a background host or a layer of a loader with required
 * plugins cannot be started, before anything is. *layers is the layers, in the order hosts' layer_start answered them,
 * the front door's first, and starts holds them in that order after the background hosts.
 */
static cJSON *starts_of(const host_context *context, const char *loader_id, const loader_start *loader, cJSON **layers,
                        cJSON **refusal) {
    cJSON *starts = cJSON_CreateObject();
    const cJSON *background = cJSON_GetObjectItemCaseSensitive(loader->standard, "background");
    *layers = NULL;
    for (const cJSON *id = starts == NULL || background == NULL ? NULL : background->child; id != NULL; id = id->next) {
        cJSON *start = cJSON_IsString(id) ? host_start_of(context, id->valuestring, NULL, 0, refusal) : NULL;
        if (start == NULL || !cJSON_AddItemToObject(starts, id->valuestring, start)) {
            cJSON_Delete(start);
            cJSON_Delete(starts);
            return NULL;
        }
    }
    *layers = starts == NULL ? NULL : layers_of(context, loader_id, loader, refusal);
    if (*layers == NULL || !add_layer_starts(starts, *layers)) {
        cJSON_Delete(*layers);
        cJSON_Delete(starts);
        *layers = NULL;
        return NULL;
    }
    return starts;
}

static void hold_for_application(double pid, void *context) {
    launch_watch *watched = context;
    host_hold_for_application(watched->session, pid);
    host_start_watching(watched->session);
}

static void stamp_run(void *context) {
    launch_watch *watched = context;
    host_stamp_own_run(&watched->run);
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

static int run_application(launch_session *session, const char *binary, const cJSON *arguments,
                           const cJSON *environment) {
    cJSON *refusal = NULL;
    launch_watch watched = {session, {NULL, NULL, NULL}};
    host_start_own_run(&watched.run, session->context);
    host_child_watch watch = {hold_for_application, watched.run.record != NULL ? stamp_run : NULL,
                              HOST_OWN_RUN_INTERVAL_MILLISECONDS, &watched};
    int exit_code = 1;
    int ran = host_run_child(binary, arguments, environment, &watch, &exit_code, &refusal);
    host_finish_own_run(&watched.run);
    return ran ? exit_code : host_refuse(refusal);
}

static void write_warnings(const cJSON *warnings) {
    const cJSON *warning;
    cJSON_ArrayForEach(warning, warnings) {
        host_write(1, "spisor: ");
        host_write(1, warning->valuestring);
        host_write(1, "\n");
    }
}

/** Adds to environment what the standard declares for this session (session_variables.h); 0 when memory runs out. */
static int add_session_variables(const host_context *context, const loader_start *loader, const cJSON *models,
                                 const cJSON *mapped, cJSON *environment, cJSON *warnings) {
    cJSON *refusal = NULL;
    cJSON *settings = host_settings_of(context, host_text(loader->registration, "home"), &refusal);
    session_facts facts = {models, mapped, 0, settings};
    int added = (settings != NULL || refusal != NULL) &&
                host_session_has_provider(context->cache, loader->plugins, loader->standard, &facts.has_provider) &&
                host_add_session_variables(environment, loader->standard, &facts, warnings);
    cJSON_Delete(refusal);
    cJSON_Delete(settings);
    return added;
}

/**
 * The environment the application of loader_id starts with once its front door published `published`: its own login
 * kept, the models of its front door's map handed and the session's variables added, each fault written to stderr;
 * NULL with *refusal set as runtime_front_door_models refuses, or with it NULL when memory runs out.
 */
static cJSON *launch_environment(const host_context *context, const char *loader_id, const loader_start *loader,
                                 const cJSON *published, cJSON **refusal) {
    runtime_front_door_places places = {context->cache, context->state, context->portable,
                                        host_text(loader->registration, "home")};
    cJSON *models = cJSON_CreateObject();
    cJSON *mapped = cJSON_CreateArray();
    cJSON *warnings = cJSON_CreateArray();
    int handed = models != NULL && mapped != NULL && warnings != NULL &&
                 runtime_front_door_models(&places, loader_id, loader->standard, models, mapped, warnings, refusal);
    cJSON *environment =
        handed ? host_application_environment(context->environment, published, models, loader->standard) : NULL;
    if (environment != NULL && !add_session_variables(context, loader, models, mapped, environment, warnings)) {
        cJSON_Delete(environment);
        environment = NULL;
    }
    write_warnings(warnings);
    cJSON_Delete(warnings);
    cJSON_Delete(mapped);
    cJSON_Delete(models);
    return environment;
}

static int run_held(const host_context *context, const char *loader_id, const loader_start *loader,
                    const cJSON *layers, const char *binary, const cJSON *starts, const cJSON *arguments) {
    cJSON *refusal = NULL;
    launch_session session = {.context = context, .loader_id = loader_id, .starts = starts, .layers = layers,
                              .holder = host_process_id()};
    if (!host_open_session(&session, &refusal)) {
        return host_refuse(refusal);
    }
    cJSON *environment = launch_environment(context, loader_id, loader, session.published, &refusal);
    int code = environment == NULL ? host_refuse(refusal) : run_application(&session, binary, arguments, environment);
    host_close_session(&session);
    cJSON_Delete(environment);
    return code;
}

/**
 * Starts loader_id as every start does, holds the hosts it keeps running, runs the application as this
 * process's child with arguments, and answers the application's exit code once the holds are dropped.
 * Whatever can be refused (no registration, no application on the PATH, a background host that cannot be
 * started) is refused before anything is held or started.
 */
static int launch(const host_context *context, const char *loader_id, int count, char **arguments) {
    loader_start loader;
    cJSON *refusal = NULL;
    char *binary = host_start_loader(context, loader_id, &loader, &refusal) ? application_binary(context, loader.standard, &refusal)
                                                                             : NULL;
    int required = binary != NULL && runtime_check_required_plugins(context->cache, context->portable, loader_id,
                                                                    host_text(loader.registration, "home"),
                                                                    loader.standard, &refusal);
    cJSON *layers = NULL;
    cJSON *starts = required ? starts_of(context, loader_id, &loader, &layers, &refusal) : NULL;
    cJSON *passed = starts == NULL ? NULL : application_arguments(count, arguments);
    int code = passed == NULL ? host_refuse(refusal) : run_held(context, loader_id, &loader, layers, binary, starts, passed);
    cJSON_Delete(passed);
    cJSON_Delete(starts);
    cJSON_Delete(layers);
    spisor_memory_release(binary);
    host_finish_loader(&loader);
    return code;
}

/** @implNote Read by hand, never as options, since every argument after the loader id is the application's, flags and a leading -- included. */
int host_command_launch(int count, char **arguments) {
    if (count < 1 || arguments[0][0] == 0) {
        return host_misuse("launch needs the loader id");
    }
    host_context context;
    cJSON *refusal = NULL;
    int code = host_open_context(&context, &refusal) ? launch(&context, arguments[0], count - 1, arguments + 1)
                                                    : host_refuse(refusal);
    host_close_context(&context);
    return code;
}
