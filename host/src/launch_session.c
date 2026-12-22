#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "launch_session.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "host_holds.h"
#include "host_output.h"
#include "holders.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "processes.h"
#include "processes_holders.h"
#include "ready_timeout.h"
#include "session_layers.h"
#include "session_wire.h"
#include "spisor/file.h"
#include "spisor/lock.h"
#include "thread.h"

#define LOCK_EXTENSION ".launch.lock"
#define POLL_MILLISECONDS 10
#define NOT_READY_FIX "try the launch again; if the session host keeps failing to start, turn off the plugins the settings enable"
#define HOLD_FIX "nothing is needed now; the application runs, and a background host it lacks starts with the next launch"
/** How many looks in a row find a layer that runs unstamped, as after a machine slept, before it counts as ended. */
#define LOOKS_BEFORE_BROKEN 3

/** How far a layer has to have come for a wait to end. */
typedef enum layer_goal { GOAL_PLANNED, GOAL_READY } layer_goal;

/** How a look found one layer. */
typedef enum layer_state { LAYER_STARTING, LAYER_ARRIVED, LAYER_FAILED } layer_state;

static const char *identity_of(const cJSON *layer) {
    return runtime_json_text(layer, "hostId");
}

static double pid_of(const launch_session *session, const cJSON *layer) {
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(session->pids, identity_of(layer));
    return cJSON_IsNumber(pid) ? pid->valuedouble : 0;
}

static int keep_pid(launch_session *session, const cJSON *layer, double pid) {
    cJSON *kept = cJSON_GetObjectItemCaseSensitive(session->pids, identity_of(layer));
    if (kept != NULL) {
        (void)cJSON_SetNumberValue(kept, pid);
        return 1;
    }
    return cJSON_AddNumberToObject(session->pids, identity_of(layer), pid) != NULL;
}

/** What the launch may take in all: what one layer may take to be ready, for each of its layers. */
static double allowed_milliseconds(const launch_session *session) {
    int layers = cJSON_GetArraySize(session->layers);
    return (double)host_ready_timeout_milliseconds() * (layers < 1 ? 1 : layers);
}

static cJSON *timeout_refusal(const launch_session *session, const char *host_id) {
    char seconds[32];
    snprintf(seconds, sizeof seconds, "%g", allowed_milliseconds(session) / 1000.0);
    const char *parts[5] = {"the session host of ", host_id, " did not become ready within ", seconds, " seconds"};
    return runtime_cache_refusal(parts, 5, NOT_READY_FIX);
}

static cJSON *lock_refusal(const launch_session *session, const char *path, int waited) {
    const char *busy[3] = {"another launch of ", session->loader_id, " is still starting its layers"};
    const char *unusable[2] = {"the launch lock could not be taken at ", path};
    return waited ? runtime_cache_refusal(busy, 3, "try the launch again once that one has started its application")
                  : runtime_cache_refusal(unusable, 2, "check that SPISOR_STATE names a writable folder, then try again");
}

/** Tries for the lock at path until deadline: SPISOR_NONE when another launch held it all that time. */
static spisor_status take_lock(const char *path, double deadline, spisor_lock **lock) {
    spisor_status status = spisor_try_lock_file(path, lock);
    while (status == SPISOR_NONE && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        status = spisor_try_lock_file(path, lock);
    }
    return status;
}

/** Takes the loader's launch lock, one launch at a time forming its session; NULL with *refusal set, or out of memory. */
static spisor_lock *lock_session(const launch_session *session, double deadline, cJSON **refusal) {
    char *problem = NULL;
    char *folder = runtime_processes_folder(session->context->state);
    char *path = runtime_holders_path(session->context->state, session->loader_id, LOCK_EXTENSION, &problem);
    spisor_lock *lock = NULL;
    spisor_status status = folder == NULL || path == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    if (status == SPISOR_OK) {
        status = take_lock(path, deadline, &lock);
    }
    if (status == SPISOR_NONE || status == SPISOR_REFUSED) {
        *refusal = lock_refusal(session, path, status == SPISOR_NONE);
    }
    spisor_memory_release(problem);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return lock;
}

static runtime_session_place place_of(const launch_session *session) {
    runtime_session_place place = {session->context->state, session->loader_id,
                                   runtime_json_text(cJSON_GetArrayItem(session->layers, 0), "language"),
                                   session->context->environment};
    return place;
}

/** Makes holder a holder of each layer that runs, starting none; 0 with *refusal set or out of memory. */
static int join_layers(launch_session *session, double holder, cJSON **refusal) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        int out_of_memory = 0;
        double pid = 0;
        runtime_processes_join(session->context->state, identity_of(layer), holder, &pid, &out_of_memory, refusal);
        if (out_of_memory || *refusal != NULL || !keep_pid(session, layer, pid)) {
            return 0;
        }
    }
    return 1;
}

/** Whether layer, read as it runs now, no longer belongs to the session whose wire record is wire, NULL for none. */
static int is_broken(const runtime_session_layer *read, const cJSON *layer, const cJSON *wire) {
    int crosses = wire != NULL || runtime_layer_session(read) != NULL;
    return crosses && !runtime_is_layer_whole(read, runtime_json_text(layer, "language"),
                                              cJSON_GetObjectItemCaseSensitive(wire, "endpoints"));
}

/** Sets *pid to the process of layer that a new one takes the place of, 0 for none; 0 when memory runs out. */
static int find_replaced(const launch_session *session, const cJSON *layer, double *pid) {
    runtime_session_place place = place_of(session);
    runtime_session_layer read;
    int out_of_memory = 0;
    *pid = 0;
    if (pid_of(session, layer) == 0) {
        return 1;
    }
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    int found = !out_of_memory && runtime_read_session_layer(session->context->state, identity_of(layer), &read);
    if (found) {
        *pid = is_broken(&read, layer, wire) ? pid_of(session, layer) : 0;
        runtime_free_session_layer(&read);
    }
    cJSON_Delete(wire);
    return found;
}

/** Holds layer, a new process taking the place of one that no longer belongs to the session; 0 as the hold refuses. */
static int hold_layer(launch_session *session, const cJSON *layer, cJSON **refusal) {
    const cJSON *start = cJSON_GetObjectItemCaseSensitive(session->starts, identity_of(layer));
    runtime_processes_hold_request request = {
        session->context->state,
        identity_of(layer),
        session->holder,
        {runtime_json_text(start, "executable"), cJSON_GetObjectItemCaseSensitive(start, "arguments"),
         cJSON_GetObjectItemCaseSensitive(start, "environment"), runtime_json_text(start, "directory"),
         RUNTIME_DETACHED_NO_CONSOLE},
        0};
    cJSON *held = find_replaced(session, layer, &request.replaced) ? runtime_processes_hold(&request, refusal) : NULL;
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(held, "pid");
    int kept = cJSON_IsNumber(pid) && keep_pid(session, layer, pid->valuedouble);
    cJSON_Delete(held);
    return kept;
}

/** Holds the background hosts, which come before the layers in the session's starts. */
static int hold_background(const launch_session *session, double holder, cJSON **refusal) {
    cJSON *background = cJSON_CreateObject();
    int count = cJSON_GetArraySize(session->starts) - cJSON_GetArraySize(session->layers);
    for (int index = 0; background != NULL && index < count; index++) {
        cJSON *start = cJSON_GetArrayItem(session->starts, index);
        if (!cJSON_AddItemReferenceToObject(background, start->string, start)) {
            cJSON_Delete(background);
            background = NULL;
        }
    }
    int held = background != NULL && host_hold_all(session->context, background, holder, NULL, refusal);
    cJSON_Delete(background);
    return held;
}

static cJSON *published_refusal(const cJSON *record) {
    const char *parts[1] = {runtime_json_text(record, "refused")};
    const char *fix = runtime_json_text(record, "fix");
    return runtime_cache_refusal(parts, 1, fix == NULL ? NOT_READY_FIX : fix);
}

static cJSON *ended_refusal(const launch_session *session, const cJSON *layer) {
    const char *parts[5] = {"the ", runtime_json_text(layer, "language"), " layer of ", session->loader_id,
                            " ended before it was ready"};
    return runtime_cache_refusal(parts, 5, NOT_READY_FIX);
}

static int is_written_by(const cJSON *record, double pid) {
    const cJSON *writer = cJSON_GetObjectItemCaseSensitive(record, "pid");
    return cJSON_IsNumber(writer) && writer->valuedouble == pid;
}

static int is_at(const cJSON *record, layer_goal goal) {
    return record != NULL &&
           (goal == GOAL_PLANNED || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(record, "planned")));
}

/** @implNote The process is looked at before its record, so one that published and then ended is never read as mute. */
static layer_state look_at(const launch_session *session, const cJSON *layer, layer_goal goal, cJSON **refusal) {
    int out_of_memory = 0;
    double pid = pid_of(session, layer);
    int alive = runtime_process_is_alive(pid);
    cJSON *record = runtime_read_ready_record(session->context->state, identity_of(layer), &out_of_memory);
    const cJSON *own = is_written_by(record, pid) ? record : NULL;
    layer_state state = out_of_memory ? LAYER_FAILED : is_at(own, goal) ? LAYER_ARRIVED : LAYER_STARTING;
    if (runtime_json_text(own, "refused") != NULL) {
        *refusal = published_refusal(own);
        state = LAYER_FAILED;
    } else if (!alive && !out_of_memory) {
        *refusal = ended_refusal(session, layer);
        state = LAYER_FAILED;
    }
    cJSON_Delete(record);
    return state;
}

/**
 * Looks once at the first count layers: 1 once each arrived at goal, 0 when one has not, *waited then its identity, -1
 * with *refusal set when one refused or ended, or with it NULL when memory runs out.
 *
 * @implNote The last first, so an exporter's own refusal is reported before the importer's that names it.
 */
static int have_arrived(const launch_session *session, int count, layer_goal goal, const char **waited,
                        cJSON **refusal) {
    int arrived = 1;
    for (int index = count - 1; index >= 0; index--) {
        const cJSON *layer = cJSON_GetArrayItem(session->layers, index);
        layer_state state = look_at(session, layer, goal, refusal);
        if (state == LAYER_FAILED) {
            return -1;
        }
        if (state == LAYER_STARTING) {
            *waited = identity_of(layer);
            arrived = 0;
        }
    }
    return arrived;
}

static int await_layers(const launch_session *session, int count, layer_goal goal, double deadline, cJSON **refusal) {
    const char *waited = NULL;
    int arrived = have_arrived(session, count, goal, &waited, refusal);
    while (arrived == 0 && runtime_clock_milliseconds() < deadline) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        arrived = have_arrived(session, count, goal, &waited, refusal);
    }
    if (arrived == 0) {
        *refusal = timeout_refusal(session, waited);
    }
    return arrived == 1;
}

/** Holds every layer, each once the one before has planned its run. */
static int hold_layers(launch_session *session, double deadline, cJSON **refusal) {
    int count = cJSON_GetArraySize(session->layers);
    int held = 1;
    for (int index = 0; held && index < count; index++) {
        held = hold_layer(session, cJSON_GetArrayItem(session->layers, index), refusal) &&
               (count == 1 || await_layers(session, index + 1, GOAL_PLANNED, deadline, refusal));
    }
    return held;
}

/**
 * Joins what lives of the session, then starts the rest of it.
 *
 * @implNote Joined first and settled after: a layer nobody holds may leave at any moment, so what lives is only known
 * once this launch holds it.
 */
static int form_session(launch_session *session, double deadline, cJSON **refusal) {
    runtime_session_place place = place_of(session);
    if (cJSON_GetArraySize(session->layers) < 2) {
        return hold_layers(session, deadline, refusal);
    }
    spisor_lock *lock = lock_session(session, deadline, refusal);
    int formed = lock != NULL && join_layers(session, session->holder, refusal) &&
                 runtime_settle_session_wire(&place, NULL, refusal) && hold_layers(session, deadline, refusal);
    spisor_unlock(lock);
    return formed;
}

static cJSON *environment_in(const cJSON *record) {
    const cJSON *environment = cJSON_GetObjectItemCaseSensitive(record, "environment");
    return runtime_processes_is_environment(environment) ? cJSON_Duplicate(environment, 1) : cJSON_CreateObject();
}

static void write_warnings(const cJSON *record) {
    const cJSON *warning;
    cJSON_ArrayForEach(warning, cJSON_GetObjectItemCaseSensitive(record, "warnings")) {
        host_write(1, "spisor: ");
        host_write(1, cJSON_IsString(warning) ? warning->valuestring : "");
        host_write(1, "\n");
    }
}

/** Reads what each ready layer published, the front door's environment answered; NULL when memory runs out. */
static cJSON *read_published(launch_session *session, int warns) {
    cJSON *environment = NULL;
    const cJSON *layer;
    session->crosses = 0;
    if (cJSON_GetArraySize(session->layers) == 0) {
        return cJSON_CreateObject();
    }
    cJSON_ArrayForEach(layer, session->layers) {
        int out_of_memory = 0;
        cJSON *record = runtime_read_ready_record(session->context->state, identity_of(layer), &out_of_memory);
        if (layer == session->layers->child && !out_of_memory) {
            environment = environment_in(record);
        }
        session->crosses |= cJSON_GetObjectItemCaseSensitive(record, "session") != NULL;
        if (warns) {
            write_warnings(record);
        }
        cJSON_Delete(record);
        if (out_of_memory || environment == NULL) {
            cJSON_Delete(environment);
            return NULL;
        }
    }
    return environment;
}

/**
 * Forms the session and waits for it whole; the environment its front door publishes, NULL as host_open_session.
 *
 * @implNote One deadline for every wait, the one for another launch's lock included, on a clock no change of the wall
 * clock moves. The layers wait for each other for as long as they are held, so it ends their waits too.
 */
static cJSON *formed_session(launch_session *session, int warns, cJSON **refusal) {
    double deadline = runtime_clock_milliseconds() + allowed_milliseconds(session);
    int ready = form_session(session, deadline, refusal) &&
                await_layers(session, cJSON_GetArraySize(session->layers), GOAL_READY, deadline, refusal);
    return ready ? read_published(session, warns) : NULL;
}

int host_open_session(launch_session *session, cJSON **refusal) {
    *refusal = NULL;
    session->pids = cJSON_CreateObject();
    int held = session->pids != NULL && hold_background(session, session->holder, refusal);
    session->published = held ? formed_session(session, 1, refusal) : NULL;
    if (session->published == NULL) {
        if (held) {
            host_release_all(session->context, session->starts, session->holder);
        }
        cJSON_Delete(session->pids);
        session->pids = NULL;
    }
    return session->published != NULL;
}

/** @implNote A layer that ended since is not started by the hold, which would start it outside the session. */
void host_hold_for_application(launch_session *session, double application) {
    cJSON *refusal = NULL;
    int held = session->crosses ? hold_background(session, application, &refusal) &&
                                      join_layers(session, application, &refusal)
                                : host_hold_all(session->context, session->starts, application, NULL, &refusal);
    if (session->crosses || held) {
        session->application = application;
    }
    if (!held) {
        host_write(1, "spisor could not hold the background hosts for the application: ");
        host_write(1, refusal == NULL ? "out of memory" : runtime_json_text(refusal, "message"));
        host_write(1, "\nfix: " HOLD_FIX "\n");
    }
    cJSON_Delete(refusal);
}

/** Whether layer belongs to the session, its process kept, and *ended set when the one this launch knew is gone. */
static int is_whole(launch_session *session, const cJSON *layer, const cJSON *wire, int *ended) {
    runtime_session_layer read;
    if (!runtime_read_session_layer(session->context->state, identity_of(layer), &read)) {
        return 1;
    }
    int whole = read.record != NULL && !is_broken(&read, layer, wire);
    if (whole) {
        (void)keep_pid(session, layer, read.pid);
    }
    *ended = *ended || !runtime_process_is_alive(pid_of(session, layer));
    runtime_free_session_layer(&read);
    return whole;
}

/** Whether every layer belongs to the session; memory running out finds nothing broken. */
static int is_session_whole(launch_session *session, int *ended) {
    runtime_session_place place = place_of(session);
    int out_of_memory = 0;
    int whole = 1;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        whole = (out_of_memory || is_whole(session, layer, wire, ended)) && whole;
    }
    cJSON_Delete(wire);
    return whole;
}

static void release_session(const launch_session *session) {
    if (session->application != 0) {
        host_release_all(session->context, session->starts, session->application);
    }
    host_release_all(session->context, session->starts, session->holder);
}

static int join_for_application(launch_session *session, cJSON **refusal) {
    return session->application == 0 || join_layers(session, session->application, refusal);
}

/** Holds again the layers another launch repaired after this one had given up. */
static void take_up_again(launch_session *session) {
    cJSON *refusal = NULL;
    session->gave_up = !(join_layers(session, session->holder, &refusal) && join_for_application(session, &refusal));
    cJSON_Delete(refusal);
}

static void write_about_layer(const launch_session *session, const char *what) {
    host_write(1, "spisor: a layer of ");
    host_write(1, session->loader_id);
    host_write(1, what);
}

static void give_up(launch_session *session, const cJSON *refusal) {
    write_about_layer(session, " ended and could not be started again, so this application lost its plugins: ");
    host_print_refusal(refusal);
    release_session(session);
    session->gave_up = 1;
}

static void repair_session(launch_session *session) {
    cJSON *refusal = NULL;
    cJSON *published = formed_session(session, 0, &refusal);
    session->crosses = 1;
    if (published == NULL || !join_for_application(session, &refusal)) {
        give_up(session, refusal);
    } else if (!cJSON_Compare(published, session->published, 1)) {
        write_about_layer(session, " was started again with other settings than this application was handed\n"
                                   "fix: close the application and start it again\n");
        cJSON_Delete(session->published);
        session->published = published;
        published = NULL;
    }
    cJSON_Delete(published);
    cJSON_Delete(refusal);
}

void host_watch_session(launch_session *session) {
    int ended = 0;
    if (!session->crosses) {
        return;
    }
    if (is_session_whole(session, &ended)) {
        session->broken_looks = 0;
        if (session->gave_up) {
            take_up_again(session);
        }
    } else if (!session->gave_up && (++session->broken_looks >= LOOKS_BEFORE_BROKEN || ended)) {
        session->broken_looks = 0;
        repair_session(session);
    }
}

void host_close_session(launch_session *session) {
    release_session(session);
    cJSON_Delete(session->pids);
    cJSON_Delete(session->published);
    session->pids = NULL;
    session->published = NULL;
}
