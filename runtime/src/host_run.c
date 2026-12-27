#include "host_run.h"
#include "host_run_leaving.h"
#include "allocation.h"

#include <string.h>

#include <weivel/host.h>

#include "action_inputs.h"
#include "boot.h"
#include "boot_hint.h"
#include "cache_locate.h"
#include "refusal_json.h"
#include "exposed_input.h"
#include "held_secrets.h"
#include "secret_pipe.h"
#include "catalog_patterns.h"
#include "host_front_door.h"
#include "host_references.h"
#include "host_run_session.h"
#include "hosts_start.h"
#include "install_entries.h"
#include "json_service.h"
#include "node_json_file.h"
#include "paths.h"
#include "places.h"
#include "processes_ready.h"
#include "registry.h"
#include "run_result.h"
#include "scope_host.h"
#include "session_view.h"
#include "naula/json.h"
#include "spisor/path.h"
#include "ui.h"
#include "text_copy.h"
#include "json_members.h"

#define ACTION_WORD "action"
#define IN_PROCESS_WORD "in-process"
#define ANCHOR_WORD "anchor"
#define USAGE_MESSAGE                                                                                         \
    "the host takes its layer's language, as a catalog names a plugin's, then a loader id, alone, followed by " \
    "in-process or anchor, or followed by action, a plugin, an action, its input as a JSON object and the "    \
    "path of its result, if any"
#define USAGE_FIX                                                                                                  \
    "start it with <language> <loader id>, with in-process or anchor after the loader id, or with action "         \
    "<plugin> <action> <input json object> [<result path>] after the loader id"
#define RESULT_FIX "name a file directly inside the results folder of the state place, by an absolute path"
#define SCOPES_FIX "check that the loader's registered home and the places are absolute folders, then try again"

/**
 * What a run's arguments name: its layer's language and that language's language-host item, its loader, its mode,
 * whether a SERVE run serves its own process alone or is an anchor, and, for an ACTION run, the plugin, the action, its
 * input and the path its result is written to, NULL for none.
 */
typedef struct host_request {
    const char *language;
    char *layer_id;
    const char *host_id;
    uint32_t mode;
    int in_process;
    int anchored;
    const char *plugin;
    const char *action;
    cJSON *input;
    const char *result;
} host_request;

static cJSON *refused(const char *const *parts, size_t count, const char *fix) {
    return spisor_refusal_json(parts, count, fix);
}

/** 1 with `request` filled; 0 with `*refusal` set for arguments naming no run, or NULL when memory runs out. */
static int read_request(const char *const *arguments, size_t count, host_request *request, cJSON **refusal) {
    int out_of_memory = 0;
    memset(request, 0, sizeof *request);
    request->language = count > 0 && runtime_catalog_is_language(arguments[0]) ? arguments[0] : NULL;
    request->host_id = count > 1 ? arguments[1] : NULL;
    request->mode = count == 2 ? WEIVEL_STANDARD_HOST_SERVE : 0;
    if (count == 3) {
        request->in_process = strcmp(arguments[2], IN_PROCESS_WORD) == 0;
        request->anchored = strcmp(arguments[2], ANCHOR_WORD) == 0;
        request->mode = request->in_process || request->anchored ? WEIVEL_STANDARD_HOST_SERVE : 0;
    }
    if ((count == 6 || count == 7) && strcmp(arguments[2], ACTION_WORD) == 0) {
        request->input = NULL;
        out_of_memory = naula_json_parse_keeping_last_value((const uint8_t *)arguments[5], strlen(arguments[5]),
                                                            &request->input, &(const char *){NULL}) == NAULA_OUT_OF_MEMORY;
        request->mode = cJSON_IsObject(request->input) ? WEIVEL_STANDARD_HOST_ACTION : 0;
        request->plugin = arguments[3];
        request->action = arguments[4];
        request->result = count == 7 ? arguments[6] : NULL;
    }
    request->layer_id = request->language == NULL ? NULL : runtime_language_host_id(request->language);
    out_of_memory = out_of_memory || (request->language != NULL && request->layer_id == NULL);
    if (request->layer_id == NULL) {
        request->mode = 0;
    }
    if (request->mode == 0 && !out_of_memory) {
        *refusal = runtime_refusal(USAGE_MESSAGE, USAGE_FIX);
    }
    return request->mode != 0;
}

/** Each hinted library's id to its version, as hosts.start takes the libraries the layer loaded. */
static cJSON *library_versions(const cJSON *hint) {
    cJSON *versions = cJSON_CreateObject();
    const cJSON *library;
    cJSON_ArrayForEach(library, cJSON_GetObjectItemCaseSensitive(hint, "libraries")) {
        if (versions != NULL &&
            cJSON_AddStringToObject(versions, library->string, runtime_json_text(library, "version")) == NULL) {
            cJSON_Delete(versions);
            versions = NULL;
        }
    }
    return versions;
}

static cJSON *started_run(const host_request *request, const cJSON *environment, const cJSON *hint,
                          cJSON **refusal) {
    cJSON *versions = library_versions(hint);
    runtime_hosts_start_request start = {environment,
                                         request->host_id,
                                         request->layer_id,
                                         runtime_json_text(hint, "host"),
                                         versions,
                                         request->mode == WEIVEL_STANDARD_HOST_SERVE,
                                         request->in_process,
                                         request->language,
                                         request->mode == WEIVEL_STANDARD_HOST_ACTION ? request->plugin : NULL,
                                         request->anchored};
    cJSON *started = versions == NULL ? NULL : runtime_hosts_start(&start, refusal);
    cJSON_Delete(versions);
    return started;
}

static int add_library(cJSON *libraries, const cJSON *library) {
    const char *segments[2] = {runtime_json_text(library, "directory"), RUNTIME_LIBRARY_DECLARATION};
    char *declaration = spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
    cJSON *planned = declaration == NULL ? NULL : cJSON_CreateObject();
    int added = planned != NULL &&
                cJSON_AddStringToObject(planned, "binary", runtime_json_text(library, "binary")) != NULL &&
                cJSON_AddStringToObject(planned, "declaration", declaration) != NULL &&
                cJSON_AddItemToArray(libraries, planned);
    if (!added) {
        cJSON_Delete(planned);
    }
    spisor_memory_release(declaration);
    return added;
}

/** The hinted libraries the program loads: each with a binary, but runtime, which the program was started with. */
static cJSON *planned_libraries(const cJSON *hint) {
    cJSON *libraries = cJSON_CreateArray();
    const cJSON *library;
    cJSON_ArrayForEach(library, cJSON_GetObjectItemCaseSensitive(hint, "libraries")) {
        int loads = runtime_json_text(library, "binary") != NULL && strcmp(library->string, RUNTIME_LIBRARY_ID) != 0;
        if (libraries != NULL && loads && !add_library(libraries, library)) {
            cJSON_Delete(libraries);
            libraries = NULL;
        }
    }
    return libraries;
}

static const char *located_manifest(const cJSON *located, const char *plugin) {
    const cJSON *found;
    cJSON_ArrayForEach(found, cJSON_GetObjectItemCaseSensitive(located, "located")) {
        if (strcmp(runtime_json_text(found, "id"), plugin) == 0) {
            return runtime_json_text(found, "manifest");
        }
    }
    return NULL;
}

static cJSON *action_of(const char *manifest, const cJSON *call, const char *name) {
    const cJSON *binding = cJSON_GetObjectItemCaseSensitive(call, "binding");
    cJSON *action = cJSON_CreateObject();
    int built = action != NULL && cJSON_AddStringToObject(action, "plugin", manifest) != NULL &&
                cJSON_AddStringToObject(action, "name", name) != NULL &&
                cJSON_AddStringToObject(action, "service", runtime_json_text(binding, "service")) != NULL &&
                cJSON_AddStringToObject(action, "method", runtime_json_text(binding, "method")) != NULL &&
                runtime_add_owned(action, "arguments",
                                  cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(call, "arguments"), 1));
    if (!built) {
        cJSON_Delete(action);
        return NULL;
    }
    return action;
}

/** Lays copies of secrets over input; 0 when memory runs out. */
static int add_secrets(cJSON *input, const cJSON *secrets) {
    const cJSON *secret;
    cJSON_ArrayForEach(secret, secrets) {
        cJSON_DeleteItemFromObjectCaseSensitive(input, secret->string);
        if (cJSON_AddStringToObject(input, secret->string, secret->valuestring) == NULL) {
            return 0;
        }
    }
    return 1;
}

/**
 * Adds the secrets description's action declares to the request's input, read from this process's standard input, and
 * keeps them out of its log and its failure; 0 with *refusal set when the input's text held one or none was handed over,
 * or with it NULL when memory runs out.
 */
static int took_secrets(const host_request *request, const cJSON *description, cJSON **refusal) {
    int out_of_memory = 0;
    if (!runtime_takes_secrets(description, request->action)) {
        return 1;
    }
    *refusal = runtime_exposed_input_refusal(description, request->action, request->input, &out_of_memory);
    cJSON *secrets = *refusal != NULL || out_of_memory ? NULL : runtime_read_secret_pipe(refusal);
    int added = secrets != NULL && add_secrets(request->input, secrets);
    runtime_hold_secrets(secrets);
    return added;
}

/** The action to run: the manifest of the plan's plugin of that id, the action, and its merged arguments. */
static cJSON *planned_action(const host_request *request, const cJSON *located, cJSON **refusal) {
    const char *manifest = located_manifest(located, request->plugin);
    int out_of_memory = 0;
    cJSON *description = manifest == NULL ? NULL : runtime_read_node_json(manifest, &out_of_memory);
    cJSON *call = description != NULL && took_secrets(request, description, refusal)
                      ? runtime_ui_action(description, request->action, request->input, NULL, refusal)
                      : NULL;
    cJSON *action = call == NULL ? NULL : action_of(manifest, call, request->action);
    if (manifest == NULL) {
        const char *parts[4] = {request->plugin, " is not among the plugins ", request->host_id, " runs"};
        *refusal = refused(parts, 4, "enable the plugin in the loader's settings and install it, then try again");
    } else if (description == NULL && !out_of_memory) {
        const char *parts[4] = {"the manifest ", manifest, " of ", request->plugin};
        *refusal = refused(parts, 4, RUNTIME_REINSTALL_FIX);
    }
    cJSON_Delete(call);
    cJSON_Delete(description);
    return action;
}

/** Begins the scopes over the loader's home and the places hosts.start answered; 0 with `*refusal` as start says. */
static int scopes_began(const host_request *request, const cJSON *started, cJSON **refusal) {
    const cJSON *places = cJSON_GetObjectItemCaseSensitive(started, "places");
    runtime_scope_host host = {runtime_json_text(cJSON_GetObjectItemCaseSensitive(started, "identity"), "home"),
                               NULL,
                               runtime_json_text(places, "portable"),
                               runtime_json_text(places, "cache"),
                               runtime_json_text(places, "secretsFile"),
                               cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(places, "forceFileStore")) ? 1u : 0u,
                               cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(started, "noColor")) ? 1u : 0u};
    spisor_status status = runtime_scopes_begin(&host);
    if (status != SPISOR_OK && status != SPISOR_OUT_OF_MEMORY) {
        const char *parts[2] = {"the plugins' scopes could not begin for ", request->host_id};
        *refusal = refused(parts, 2, SCOPES_FIX);
    }
    return status == SPISOR_OK;
}

/** A copy of the identity hosts.start answered for the run; NULL when memory runs out. */
static char *run_id_of(const cJSON *started) {
    const char *run_id = runtime_json_text(started, "runId");
    char *copy = run_id == NULL ? NULL : spisor_memory_allocate(strlen(run_id) + 1);
    if (copy != NULL) {
        strcpy(copy, run_id);
    }
    return copy;
}

static runtime_host_run *new_run(const host_request *request) {
    runtime_host_run *run = spisor_memory_allocate(sizeof *run);
    char *host_id = run == NULL ? NULL : spisor_copy_text(request->host_id);
    char *result_path = host_id == NULL || request->result == NULL ? NULL : spisor_copy_text(request->result);
    if (host_id == NULL || (request->result != NULL && result_path == NULL)) {
        spisor_memory_release(host_id);
        spisor_memory_release(run);
        return NULL;
    }
    memset(run, 0, sizeof *run);
    run->update_check.lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    run->host_id = host_id;
    run->result_path = result_path;
    run->mode = request->mode;
    run->in_process = request->in_process;
    run->anchored = request->anchored;
    run->exit_code = request->mode == WEIVEL_STANDARD_HOST_ACTION ? RUNTIME_HOST_EXIT_FAILED : 0;
    return run;
}

static void free_run(runtime_host_run *run) {
    cJSON_Delete(run->started);
    cJSON_Delete(run->located);
    cJSON_Delete(run->libraries);
    cJSON_Delete(run->action);
    spisor_memory_release(run->run_id);
    spisor_memory_release(run->host_id);
    spisor_memory_release(run->result_path);
    spisor_memory_release(run->notice);
    spisor_memory_release(run->unstarted);
    spisor_memory_release(run);
}

/**
 * 1 when every plugin located has an entry; 0 with `*refusal` set naming the first that has none, since the host
 * program activates a plugin only through its entry and a plan has no plugin without one.
 */
static int has_every_entry(const cJSON *located, cJSON **refusal) {
    const cJSON *found;
    cJSON_ArrayForEach(found, cJSON_GetObjectItemCaseSensitive(located, "located")) {
        if (runtime_json_text(found, "entry") == NULL) {
            const char *parts[5] = {runtime_json_text(found, "id"), "@", runtime_json_text(found, "version"),
                                    "'s manifest ", runtime_json_text(found, "manifest")};
            char *start = spisor_joined_text(parts, 5);
            const char *message[2] = {start, " names no entry installed beside it, so the host cannot activate it"};
            *refusal = start == NULL ? NULL : refused(message, 2, RUNTIME_REINSTALL_FIX);
            spisor_memory_release(start);
            return 0;
        }
    }
    return 1;
}

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

/** Takes out of plan the plugins an anchor stands for, which run inside the application; 0 when memory runs out. */
static int start_no_plugin(cJSON *plan) {
    cJSON *none = cJSON_CreateObject();
    if (none == NULL || !cJSON_ReplaceItemInObjectCaseSensitive(plan, "plugins", none)) {
        cJSON_Delete(none);
        return 0;
    }
    return 1;
}

/** Lets the plugins ask about the run's session; 0 when memory runs out, the scopes then ended. */
static int is_session_told(const runtime_host_run *run, const char *language) {
    if (runtime_session_view_open(run, language)) {
        return 1;
    }
    runtime_scopes_end();
    return 0;
}

/** Whether the run serves beside the session's other layers, publishing to the ready record of its identity. */
static int serves_beside_layers(const host_request *request) {
    return request->mode == WEIVEL_STANDARD_HOST_SERVE && !request->in_process;
}

/** Has the front door's port ready for it to listen on, of which an anchor has none; 0 when memory runs out, the scopes then ended. */
static int is_port_settled(runtime_host_run *run, const host_request *request) {
    if (!serves_beside_layers(request) || run->anchored || runtime_settle_front_door_port(run, &run->notice)) {
        return 1;
    }
    runtime_scopes_end();
    return 0;
}

/** Fills everything the run plans past hosts.start; 0 with `*refusal` as start says, the scopes then not begun. */
static int planned(runtime_host_run *run, const host_request *request, const cJSON *hint, cJSON **refusal) {
    const char *cache = runtime_json_text(cJSON_GetObjectItemCaseSensitive(run->started, "places"), "cache");
    cJSON *plan = cJSON_GetObjectItemCaseSensitive(run->started, "plan");
    if (run->anchored && !start_no_plugin(plan)) {
        return 0;
    }
    run->libraries = run->anchored ? cJSON_CreateArray() : planned_libraries(hint);
    const cJSON *plugins = cJSON_GetObjectItemCaseSensitive(plan, "plugins");
    run->located = run->libraries == NULL ? NULL : runtime_cache_locate_plugins(cache, plugins);
    int located = run->located != NULL && has_every_entry(run->located, refusal);
    if (located && request->mode == WEIVEL_STANDARD_HOST_ACTION) {
        run->action = planned_action(request, run->located, refusal);
    }
    return located && (request->mode != WEIVEL_STANDARD_HOST_ACTION || run->action != NULL) &&
           (request->mode != WEIVEL_STANDARD_HOST_SERVE ||
            runtime_run_meets_session(run, request->language, refusal)) &&
           scopes_began(request, run->started, refusal) && is_port_settled(run, request) &&
           is_session_told(run, request->language);
}

/**
 * Publishes a SERVE run's refusal to the ready record of run_id, the run's identity, else of the loader before its
 * identity is known, so a launch waiting on it reads why it will not serve, with session, what the layer told the
 * others of itself, NULL for nothing, so a layer importing from it reads the same.
 *
 * @implNote Best effort, as hosts.start publishes its own, which is why a refusal of hosts.start is not published
 * again: the run is refused either way.
 */
static void publish_refusal(const host_request *request, const char *run_id, const cJSON *places,
                            const cJSON *session, const cJSON *refusal) {
    if (request->mode == WEIVEL_STANDARD_HOST_SERVE && !request->in_process && refusal != NULL &&
        runtime_is_plain_host_id(request->host_id)) {
        runtime_processes_publication publication = {runtime_json_text(places, "state"),
                                                     run_id == NULL ? request->host_id : run_id,
                                                     (double)current_process_id(),
                                                     NULL,
                                                     runtime_json_text(refusal, "message"),
                                                     runtime_json_text(refusal, "fix"),
                                                     0,
                                                     session,
                                                     NULL,
                                                     0,
                                                     0};
        cJSON *unpublished = NULL;
        runtime_processes_ready(&publication, &unpublished);
        cJSON_Delete(unpublished);
    }
}

/**
 * Publishes the refusal of a SERVE run whose layer has no hint under the identity its layer runs as, so a launch
 * waiting on that layer reads it, else under the loader's when the identity cannot be read.
 *
 * @implNote The refusal is the layer's own: publishing it under the loader's identity while another layer holds the
 * front door would overwrite that layer's ready record and leave this layer's waited on until it times out.
 */
static void publish_unhinted_refusal(const host_request *request, const cJSON *places, const cJSON *refusal) {
    int publishes = refusal != NULL && request->mode == WEIVEL_STANDARD_HOST_SERVE && !request->in_process &&
                    runtime_is_plain_host_id(request->host_id);
    char *identity = publishes ? runtime_read_run_identity(places, request->host_id, request->language) : NULL;
    publish_refusal(request, identity, places, NULL, refusal);
    spisor_memory_release(identity);
}

static runtime_host_run *run_of(const host_request *request, const cJSON *environment, const cJSON *hint,
                                cJSON **refusal) {
    runtime_host_run *run = new_run(request);
    if (run != NULL) {
        run->started = started_run(request, environment, hint, refusal);
        run->run_id = run->started == NULL ? NULL : run_id_of(run->started);
    }
    if (run != NULL && run->started != NULL && (run->run_id == NULL || !planned(run, request, hint, refusal))) {
        publish_refusal(request, run->run_id, cJSON_GetObjectItemCaseSensitive(run->started, "places"),
                        runtime_run_session(run), *refusal);
        runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(run->started, "plan"));
        free_run(run);
        runtime_forget_held_secrets();
        run = NULL;
    } else if (run != NULL && run->started == NULL) {
        free_run(run);
        run = NULL;
    }
    return run;
}

/** 1 when the run names no result path or one directly inside its state's results folder; 0 with *refusal set. */
static int has_usable_result(const host_request *request, const cJSON *places, cJSON **refusal) {
    int out_of_memory = 0;
    if (request->result == NULL ||
        runtime_is_result_path(runtime_json_text(places, "state"), request->result, &out_of_memory)) {
        return 1;
    }
    if (!out_of_memory) {
        const char *parts[3] = {"the result path ", request->result,
                                " is not a file directly inside the results folder of the state place"};
        *refusal = refused(parts, 3, RESULT_FIX);
    }
    return 0;
}

#if defined(RUNTIME_HOST_RUN_TEST_HOOKS)
#include "host_run_hooks.h"

static void (*call_meanwhile)(void);

void runtime_host_run_starts_with(void (*meanwhile)(void)) {
    call_meanwhile = meanwhile;
}

static void start_meanwhile(void) {
    if (call_meanwhile != NULL) {
        call_meanwhile();
    }
}
#define START_MEANWHILE() start_meanwhile()
#else
#define START_MEANWHILE() ((void)0)
#endif

runtime_host_run *runtime_host_run_start(const char *const *arguments, size_t argument_count,
                                         const cJSON *environment, cJSON **refusal) {
    host_request request;
    cJSON *places = NULL;
    cJSON *hint = NULL;
    runtime_host_run *run = NULL;
    int will_leave = 0;
    *refusal = NULL;
    if (read_request(arguments, argument_count, &request, refusal)) {
        will_leave = runtime_run_will_leave(request.mode, request.in_process);
        START_MEANWHILE();
        places = runtime_places_of_environment(environment, refusal);
    }
    if (places != NULL && !has_usable_result(&request, places, refusal)) {
        cJSON_Delete(places);
        places = NULL;
    }
    hint = places == NULL ? NULL : runtime_layer_hint(runtime_json_text(places, "cache"), request.layer_id, refusal);
    if (hint == NULL && places != NULL) {
        publish_unhinted_refusal(&request, places, *refusal);
    }
    run = hint == NULL ? NULL : run_of(&request, environment, hint, refusal);
    if (will_leave && run != NULL) {
        runtime_run_may_leave(run);
    } else if (will_leave) {
        runtime_run_did_not_start();
    }
    spisor_memory_release(request.layer_id);
    cJSON_Delete(request.input);
    cJSON_Delete(hint);
    cJSON_Delete(places);
    return run;
}

/**
 * @implNote The check reads every installed file and waits for servers, and a run waiting for that would outlast its last
 * window by it.
 */
static void end_update_check(runtime_update_check *check) {
    if (check->started) {
        download_cancel_stop(check->stop);
        runtime_thread_join(&check->thread);
    }
    download_cancel_release(check->stop);
}

/**
 * @implNote The record goes before the check is waited for: a launch waits for a run that leaves until it is gone. The
 * run's time to leave goes last, so that nothing it still waits for here takes for ever either.
 */
void runtime_host_run_end(runtime_host_run *run) {
    if (run == NULL) {
        return;
    }
    if (run->mode == WEIVEL_STANDARD_HOST_SERVE && !run->in_process) {
        runtime_withdraw_ready(runtime_json_text(cJSON_GetObjectItemCaseSensitive(run->started, "places"), "state"),
                               run->run_id, (double)current_process_id());
    }
    end_update_check(&run->update_check);
    runtime_session_view_close();
    runtime_scopes_end();
    runtime_forget_held_secrets();
    runtime_hosts_start_undo(cJSON_GetObjectItemCaseSensitive(run->started, "plan"));
    runtime_run_has_left(run);
    free_run(run);
}
