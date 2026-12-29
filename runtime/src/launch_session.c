#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "launch_session.h"

#include "json_members.h"
#include "process_alive.h"
#include "processes.h"
#include "session_forming.h"
#include "session_hanging.h"
#include "session_repair.h"

#if !defined(_WIN32)
#include <signal.h>
#endif

#define HOLD_FIX "nothing is needed now; the application runs, and holding its layers is tried again"

static void free_session(launch_session *session) {
    cJSON_Delete(session->pids);
    cJSON_Delete(session->started);
    cJSON_Delete(session->met);
    cJSON_Delete(session->unheld);
    cJSON_Delete(session->connected);
    cJSON_Delete(session->left_out);
    cJSON_Delete(session->published);
    cJSON_Delete(session->said);
    cJSON_Delete(session->told_before);
    cJSON_Delete(session->told);
    cJSON_Delete(session->refusal);
    cJSON_Delete(session->renewed);
    runtime_condition_destroy(&session->woken);
    session->pids = NULL;
    session->started = NULL;
    session->met = NULL;
    session->unheld = NULL;
    session->connected = NULL;
    session->left_out = NULL;
    session->published = NULL;
    session->said = NULL;
    session->told_before = NULL;
    session->told = NULL;
    session->refusal = NULL;
    session->renewed = NULL;
}

static void release_layers(const launch_session *session, const cJSON *layers, double holder) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, layers) {
        cJSON *refusal = NULL;
        cJSON_Delete(runtime_processes_release(session->place->state, runtime_layer_identity(layer), holder, &refusal));
        cJSON_Delete(refusal);
    }
}

static void release_for(const launch_session *session, double holder) {
    release_layers(session, session->layers, holder);
    release_layers(session, session->renewed, holder);
}

static void say_what_is_missing(launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    runtime_say_what_is_away(session, wire);
    runtime_say_what_is_paused(session, wire);
    cJSON_Delete(wire);
}

int runtime_open_session(launch_session *session, cJSON **refusal) {
    *refusal = NULL;
    session->lock = (spisor_mutex)SPISOR_MUTEX_INIT;
    runtime_condition_init(&session->woken);
    session->opened = runtime_clock_milliseconds();
    session->pids = cJSON_CreateObject();
    session->started = cJSON_CreateObject();
    session->met = cJSON_CreateObject();
    session->unheld = cJSON_CreateObject();
    session->left_out = cJSON_CreateObject();
    session->said = cJSON_CreateObject();
    session->told_before = cJSON_CreateArray();
    int is_ready = session->pids != NULL && session->started != NULL && session->met != NULL && session->unheld != NULL &&
                   session->left_out != NULL && session->said != NULL;
    session->published = is_ready ? runtime_launch_layers(session, refusal) : NULL;
    if (session->published == NULL) {
        if (is_ready) {
            release_for(session, session->holder);
            runtime_end_unready(session);
        }
        free_session(session);
        return 0;
    }
    say_what_is_missing(session);
    return 1;
}

int runtime_is_application_running(const launch_session *session) {
    return session->application != 0 && runtime_may_be_process(session->application, session->application_started);
}

/** @implNote A layer that ended since is not started by the hold, which would start it outside the session. */
void runtime_hold_for_application(launch_session *session, double application, double started) {
    cJSON *refusal = NULL;
    cJSON_Delete(session->told);
    session->told = cJSON_CreateArray();
    session->application = application;
    session->application_started = started;
    if (runtime_is_application_running(session) && !runtime_join_layers(session, application, &refusal)) {
        const char *parts[2] = {"spisor could not hold the layers of the loader for the application: ",
                                refusal == NULL ? "out of memory" : runtime_json_text(refusal, "message")};
        runtime_tell_with_fix(session, parts, 2, HOLD_FIX);
    }
    cJSON_Delete(refusal);
}

/** Waits until the next look is due or the session is closed; whether it is closed. */
static int is_closed_while_waiting(launch_session *session) {
    double until = runtime_clock_milliseconds() + runtime_watch_milliseconds(session);
    spisor_mutex_lock(&session->lock);
    while (!session->stopping && runtime_clock_milliseconds() < until) {
        runtime_condition_wait_for(&session->woken, &session->lock, until - runtime_clock_milliseconds());
    }
    int closed = session->stopping;
    spisor_mutex_unlock(&session->lock);
    return closed;
}

static void watch(void *argument) {
    launch_session *session = argument;
    while (!is_closed_while_waiting(session)) {
        runtime_watch_session(session);
    }
}

void runtime_start_watching(launch_session *session) {
    session->watching = session->watched && runtime_thread_start_beside_signals(&session->watcher, watch, session);
}

static void end_watching(launch_session *session) {
    spisor_mutex_lock(&session->lock);
    session->stopping = 1;
    runtime_condition_wake_all(&session->woken);
    spisor_mutex_unlock(&session->lock);
    if (session->watching) {
        runtime_thread_join(&session->watcher);
        session->watching = 0;
    }
}

void runtime_hold_beside_watch(launch_session *session, double application, double started) {
    int was_watching = session->watching;
    end_watching(session);
    session->stopping = 0;
    if (session->application != 0 && session->application != application) {
        release_for(session, session->application);
    }
    runtime_hold_for_application(session, application, started);
    if (was_watching) {
        runtime_start_watching(session);
    }
}

void runtime_close_session(launch_session *session) {
    end_watching(session);
    runtime_tell_again(session);
    if (session->application != 0) {
        release_for(session, session->application);
    }
    release_for(session, session->holder);
    if (session->gave_up) {
        runtime_forget_as_open(session);
    }
    runtime_end_unready(session);
    free_session(session);
}
