#include "layers_session.h"

#include <math.h>

#include "action_manifest.h"
#include "allocation.h"
#include "atomic.h"
#include "definition_support.h"
#include "json_members.h"
#include "launch_note.h"
#include "starting_layers.h"
#include "start_versions.h"
#include "process_alive.h"
#include "refusal_json.h"
#include "registry.h"
#include "required_plugins.h"
#include "run_records.h"
#include "session_entry.h"
#include "session_layers.h"
#include "session_look.h"

#ifdef _WIN32
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

/** How many sessions this process has, above 1 only until one that is refused has found that out. */
static volatile long session_count;

/** How many calls of the program's own the current thread is inside, so what it calls from there is refused. */
static _Thread_local unsigned caller_calls_on_this_thread;

int runtime_is_inside_caller(void) {
    return caller_calls_on_this_thread != 0;
}

static void tell_program(void *context, const char *line, const char *fix, int is_passing) {
    const runtime_layers_caller *program = context;
    caller_calls_on_this_thread++;
    (void)program->say(program->context, line, fix, is_passing ? 1u : 0u);
    caller_calls_on_this_thread--;
}

static int is_program_stopping(void *context, runtime_wait wait) {
    const runtime_layers_caller *program = context;
    uint32_t asked = wait == RUNTIME_WAIT_LEAVING ? RUNTIME_LAYERS_WAIT_LEAVING : RUNTIME_LAYERS_WAIT_OPENING;
    caller_calls_on_this_thread++;
    int is_stopping = program->asks_to_stop(program->context, asked) == SPISOR_REFUSED;
    caller_calls_on_this_thread--;
    return is_stopping;
}

static void queue_entry(void *context, const char *line, const char *fix, int is_passing) {
    runtime_layers_session *session = context;
    runtime_add_said(&session->said, line, fix, is_passing);
}

static int ask_program(void *context, runtime_wait wait) {
    const runtime_layers_session *session = context;
    return runtime_asks_to_stop(&session->outside, wait);
}

static int copy_place(runtime_layers_session *session, const runtime_layers_opening *opening) {
    session->place.environment = runtime_users_environment(opening->environment);
    session->place.portable = spisor_memory_duplicate_text(opening->portable);
    session->place.state = spisor_memory_duplicate_text(opening->state);
    session->place.cache = spisor_memory_duplicate_text(opening->cache);
    session->loader_id = spisor_memory_duplicate_text(opening->loader_id);
    session->seen = cJSON_CreateObject();
    return session->place.environment != NULL && session->place.portable != NULL && session->place.state != NULL &&
           session->place.cache != NULL && session->loader_id != NULL && session->seen != NULL;
}

/**
 * Decides the plugins this start runs and reads how each layer of them is started; 0 with *refusal set or out of
 * memory.
 */
static int read_starts(runtime_layers_session *session, const runtime_layers_opening *opening, cJSON **refusal) {
    session->plugins = opening->plugins != NULL
                           ? cJSON_Duplicate(opening->plugins, 1)
                           : runtime_switch_plugin_versions(&session->place, session->loader_id, session->registration,
                                                            opening->version, refusal);
    int is_ready = session->plugins != NULL &&
                   runtime_check_required_plugins(session->place.cache, session->place.portable, session->loader_id,
                                                  runtime_json_text(session->registration, "home"),
                                                  session->registration, refusal);
    session->starts = is_ready ? runtime_layers_to_start(&session->place, &session->caller, session->loader_id,
                                                         session->registration, session->plugins, refusal)
                               : NULL;
    return session->starts != NULL;
}

static int open_launch(runtime_layers_session *session, const runtime_layers_opening *opening, cJSON **refusal) {
    session->launch = (launch_session){.place = &session->place, .loader_id = session->loader_id,
                                       .layers = session->starts,
                                       .home = runtime_json_text(session->registration, "home"),
                                       .holder = (double)current_process_id(), .caller = &session->caller,
                                       .is_told_again = opening->is_told_again, .is_kept = opening->is_kept};
    session->is_open = runtime_open_session(&session->launch, refusal);
    return session->is_open;
}

static int open_all(runtime_layers_session *session, const runtime_layers_opening *opening, cJSON **refusal) {
    if (!copy_place(session, opening)) {
        return 0;
    }
    session->registration = runtime_usable_registration(session->place.state, session->loader_id, refusal);
    return session->registration != NULL && read_starts(session, opening, refusal) &&
           open_launch(session, opening, refusal);
}

/**
 * The memory of the one session there may be, its queue begun; NULL with *refusal set while there is one, or out of
 * memory.
 */
static runtime_layers_session *begin_session(const runtime_layers_opening *opening, cJSON **refusal) {
    runtime_layers_session *session = spisor_memory_allocate_zeroed(1, sizeof *session);
    if (session == NULL) {
        return NULL;
    }
    if (runtime_atomic_increment(&session_count) > 1) {
        runtime_atomic_decrement(&session_count);
        spisor_memory_release(session);
        *refusal = runtime_refusal("this process has a session of layers already, and it can have one at a time",
                                   "close and release the other session first");
        return NULL;
    }
    if (opening->program == NULL) {
        session->outside = *opening->caller;
    } else {
        session->program = *opening->program;
        session->outside = (runtime_caller){&session->program, tell_program, is_program_stopping};
    }
    session->caller = (runtime_caller){session, queue_entry, ask_program};
    runtime_open_said(&session->said, &session->outside);
    return session;
}

runtime_layers_end runtime_open_layers(const runtime_layers_opening *opening, runtime_layers_session **opened,
                                       cJSON **refusal) {
    *opened = NULL;
    *refusal = NULL;
    runtime_layers_session *session = begin_session(opening, refusal);
    if (session == NULL) {
        return RUNTIME_LAYERS_FAILED;
    }
    int is_opened = open_all(session, opening, refusal);
    runtime_drain_said(&session->said);
    int is_stopped = runtime_asks_to_stop(&session->outside, RUNTIME_WAIT_OPENING);
    if (is_opened && !is_stopped) {
        if (!opening->is_watched_later) {
            runtime_watch_layers(session);
        }
        *opened = session;
        return RUNTIME_LAYERS_OPENED;
    }
    runtime_free_layers_session(session);
    if (is_stopped) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
        return RUNTIME_LAYERS_STOPPED;
    }
    return RUNTIME_LAYERS_FAILED;
}

/** Adds the address with the session's secret in it, none while that cannot be read; 0 when memory runs out. */
static int add_asked_address(const runtime_layers_session *session, cJSON *front_door, const char *address) {
    int out_of_memory = 0;
    if (!session->launch.asks_entry) {
        return runtime_json_add_text(front_door, "askedAddress", address);
    }
    char *secret = runtime_read_entry(session->place.state, session->loader_id, &out_of_memory);
    if (secret == NULL) {
        return !out_of_memory;
    }
    char *asked = runtime_address_with_entry(address, secret);
    int added = asked != NULL && runtime_json_add_text(front_door, "askedAddress", asked);
    runtime_free_entry(asked);
    runtime_free_entry(secret);
    return added;
}

/** Whether the loader has a front door that the session goes on without. */
static int lacks_front_door(const runtime_layers_session *session) {
    return runtime_json_text(session->registration, "frontDoor") != NULL &&
           (cJSON_GetArraySize(session->starts) == 0 || session->launch.is_front_missing);
}

static const char *why_front_door_is_missing(const runtime_layers_session *session) {
    const char *language = runtime_json_text(cJSON_GetArrayItem(session->starts, 0), "language");
    return language == NULL ? NULL : runtime_json_text(session->launch.said, language);
}

/** What the front door's layer runs, NULL while there is none, or with *out_of_memory set. */
static cJSON *front_run(const runtime_layers_session *session, int *out_of_memory) {
    const cJSON *front = cJSON_GetArrayItem(session->starts, 0);
    runtime_session_layer layer;
    if (front == NULL) {
        return NULL;
    }
    *out_of_memory = !runtime_read_session_layer(session->place.state, runtime_layer_identity(front), &layer);
    if (*out_of_memory) {
        return NULL;
    }
    cJSON *run = isnan(layer.pid) ? NULL
                                  : runtime_run_of_process(session->place.state, session->loader_id, layer.pid,
                                                           out_of_memory);
    runtime_free_session_layer(&layer);
    return run;
}

/**
 * The plugin.json of the front door in the version that runs, NULL when it cannot be read, or with *out_of_memory set.
 *
 * @implNote A session that is joined goes on with the version it began with, whatever this launch would start.
 */
static cJSON *front_door_manifest(const runtime_layers_session *session, int *out_of_memory) {
    const char *front_door = runtime_json_text(session->registration, "frontDoor");
    cJSON *run = front_door == NULL ? NULL : front_run(session, out_of_memory);
    const cJSON *versions = runtime_json_text(run, front_door) == NULL ? session->plugins : run;
    cJSON *refusal = NULL;
    int is_read = front_door != NULL && !*out_of_memory;
    cJSON *manifest = is_read ? runtime_manifest_among(session->place.cache, versions, session->loader_id, front_door,
                                                       &refusal)
                              : NULL;
    *out_of_memory = *out_of_memory || (front_door != NULL && manifest == NULL && refusal == NULL);
    cJSON_Delete(refusal);
    cJSON_Delete(run);
    return manifest;
}

/** Adds what the front door says of its settings; 0 when memory runs out. */
static int add_settings(const runtime_layers_session *session, cJSON *front_door) {
    int out_of_memory = 0;
    cJSON *manifest = front_door_manifest(session, &out_of_memory);
    cJSON *config = cJSON_DetachItemFromObjectCaseSensitive(manifest, "config");
    cJSON *access = cJSON_DetachItemFromObjectCaseSensitive(manifest, "access");
    int is_config_added = config == NULL || runtime_add_owned(front_door, "config", config);
    int is_access_added = access == NULL || runtime_add_owned(front_door, "access", access);
    cJSON_Delete(manifest);
    return !out_of_memory && is_config_added && is_access_added;
}

cJSON *runtime_layers_front_door_of(const runtime_layers_session *session) {
    const cJSON *published = session->launch.published;
    const char *address = runtime_json_text(published, "address");
    int is_missing = lacks_front_door(session);
    cJSON *front_door = cJSON_CreateObject();
    int is_built = front_door != NULL && (!is_missing || cJSON_AddTrueToObject(front_door, "missing") != NULL) &&
                   runtime_json_add_text(front_door, "why", is_missing ? why_front_door_is_missing(session) : NULL) &&
                   runtime_json_add_text(front_door, "address", address) &&
                   (address == NULL || add_asked_address(session, front_door, address)) &&
                   runtime_json_add_text(front_door, "authorization", runtime_json_text(published, "authorization")) &&
                   add_settings(session, front_door);
    if (!is_built) {
        runtime_free_front_door(front_door);
        front_door = NULL;
    }
    return front_door;
}

void runtime_free_front_door(cJSON *front_door) {
    if (front_door != NULL) {
        runtime_overwrite_json_texts(front_door);
        cJSON_Delete(front_door);
    }
}

void runtime_watch_layers(runtime_layers_session *session) {
    runtime_start_watching(&session->launch);
}

void runtime_await_all_said(runtime_layers_session *session) {
    runtime_drain_said(&session->said);
}

void runtime_hold_layers_for(runtime_layers_session *session, double process, double started) {
    runtime_hold_beside_watch(&session->launch, process, started);
}

void runtime_hold_for_launched(runtime_layers_session *session, double process) {
    runtime_hold_for_application(&session->launch, process, runtime_process_start(process));
    runtime_watch_layers(session);
}

int runtime_close_layers(runtime_layers_session *session) {
    int is_whole = !session->is_open || runtime_give_session_back(&session->launch);
    if (is_whole && session->is_open) {
        session->is_open = 0;
        runtime_end_session(&session->launch);
    }
    runtime_drain_said(&session->said);
    return is_whole;
}

void runtime_free_layers_session(runtime_layers_session *session) {
    if (session == NULL) {
        return;
    }
    if (session->is_open) {
        runtime_close_session(&session->launch);
    }
    runtime_close_said(&session->said);
    cJSON_Delete(session->seen);
    cJSON_Delete(session->starts);
    cJSON_Delete(session->plugins);
    cJSON_Delete(session->registration);
    spisor_memory_release(session->loader_id);
    spisor_memory_release((char *)session->place.cache);
    spisor_memory_release((char *)session->place.state);
    spisor_memory_release((char *)session->place.portable);
    cJSON_Delete(session->place.environment);
    spisor_memory_release(session);
    runtime_atomic_decrement(&session_count);
}
