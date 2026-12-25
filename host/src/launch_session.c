#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "launch_session.h"

#include "host_holds.h"
#include "json_members.h"
#include "processes.h"
#include "session_forming.h"
#include "session_hanging.h"
#include "session_repair.h"

#if !defined(_WIN32)
#include <signal.h>
#endif

#define HOLD_FIX "nothing is needed now; the application runs, and a background host it lacks starts with the next launch"

/** Holds the background hosts, which come before the layers in the session's starts. */
static int hold_background(const launch_session *session, double holder, cJSON **refusal) {
    cJSON *background = cJSON_CreateObject();
    const cJSON *layer = cJSON_GetArrayItem(session->layers, 0);
    const char *first = layer == NULL ? NULL : host_layer_identity(layer);
    cJSON *start = session->starts->child;
    while (background != NULL && start != NULL &&
           start != cJSON_GetObjectItemCaseSensitive(session->starts, first == NULL ? "" : first)) {
        if (!cJSON_AddItemReferenceToObject(background, start->string, start)) {
            cJSON_Delete(background);
            background = NULL;
        }
        start = start->next;
    }
    int held = background != NULL && host_hold_all(session->context, background, holder, NULL, refusal);
    cJSON_Delete(background);
    return held;
}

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

static void release_for(const launch_session *session, double holder) {
    const cJSON *layer;
    host_release_all(session->context, session->starts, holder);
    cJSON_ArrayForEach(layer, session->renewed) {
        cJSON *refusal = NULL;
        cJSON_Delete(runtime_processes_release(session->context->state, host_layer_identity(layer), holder, &refusal));
        cJSON_Delete(refusal);
    }
}

static void say_what_is_missing(launch_session *session) {
    runtime_session_place place = host_session_place(session);
    int out_of_memory = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    host_say_what_is_away(session, wire);
    host_say_what_is_paused(session, wire);
    cJSON_Delete(wire);
}

int host_open_session(launch_session *session, cJSON **refusal) {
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
    int held = session->pids != NULL && session->started != NULL && session->met != NULL && session->unheld != NULL &&
               session->left_out != NULL && session->said != NULL &&
               hold_background(session, session->holder, refusal);
    session->published = held ? host_launch_layers(session, refusal) : NULL;
    if (session->published == NULL) {
        if (held) {
            release_for(session, session->holder);
            host_end_unready(session);
        }
        free_session(session);
        return 0;
    }
    say_what_is_missing(session);
    return 1;
}

/** @implNote A layer that ended since is not started by the hold, which would start it outside the session. */
void host_hold_for_application(launch_session *session, double application) {
    cJSON *refusal = NULL;
    session->told = cJSON_CreateArray();
    int held = session->watched ? hold_background(session, application, &refusal) &&
                                      host_join_layers(session, application, &refusal)
                                : host_hold_all(session->context, session->starts, application, NULL, &refusal);
    if (session->watched || held) {
        session->application = application;
    }
    if (!held) {
        const char *parts[2] = {"spisor could not hold the background hosts for the application: ",
                                refusal == NULL ? "out of memory" : runtime_json_text(refusal, "message")};
        const char *fix[1] = {"fix: " HOLD_FIX};
        host_tell(session, parts, 2);
        host_tell(session, fix, 1);
    }
    cJSON_Delete(refusal);
}

/** Waits until the next look is due or the session is closed; whether it is closed. */
static int is_closed_while_waiting(launch_session *session) {
    double until = runtime_clock_milliseconds() + host_watch_milliseconds(session);
    spisor_mutex_lock(&session->lock);
    while (!session->stopping && runtime_clock_milliseconds() < until) {
        runtime_condition_wait_for(&session->woken, &session->lock, until - runtime_clock_milliseconds());
    }
    int closed = session->stopping;
    spisor_mutex_unlock(&session->lock);
    return closed;
}

/** @implNote The thread that waits for the application handles its signals, so this one takes none. */
static void leave_signals_to_the_wait(void) {
#if !defined(_WIN32)
    sigset_t every;
    sigfillset(&every);
    pthread_sigmask(SIG_BLOCK, &every, NULL);
#endif
}

static void watch(void *argument) {
    launch_session *session = argument;
    leave_signals_to_the_wait();
    while (!is_closed_while_waiting(session)) {
        host_watch_session(session);
    }
}

void host_start_watching(launch_session *session) {
    session->watching = session->watched && runtime_thread_start(&session->watcher, watch, session);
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

void host_close_session(launch_session *session) {
    end_watching(session);
    host_tell_again(session);
    if (session->application != 0) {
        release_for(session, session->application);
    }
    release_for(session, session->holder);
    if (session->gave_up) {
        host_forget_as_open(session);
    }
    host_end_unready(session);
    free_session(session);
}
