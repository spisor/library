#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_hanging.h"

#include <math.h>

#include "alive_stamp.h"
#include "file_times.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "ready_timeout.h"
#include "session_endpoint.h"
#include "session_forming.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "thread.h"

#define ENDING_MILLISECONDS 2000
#define POLL_MILLISECONDS 10
#define LOCK_MILLISECONDS 1000

static const cJSON *start_of(const launch_session *session, const cJSON *layer) {
    return cJSON_GetObjectItemCaseSensitive(session->started, host_layer_identity(layer));
}

/** For how long the layer has been starting, by this launch's own start of it, else by the record it wrote. */
static double starting_for(const launch_session *session, const cJSON *layer, const layer_look *look) {
    const cJSON *start = start_of(session, layer);
    double pid = runtime_number_or_nan(start, "pid");
    double published = runtime_number_or_nan(look->record, "publishedAt");
    return pid == look->pid    ? runtime_clock_milliseconds() - runtime_number_or_nan(start, "since")
           : !isnan(published) ? runtime_now_milliseconds() - published
                               : runtime_clock_milliseconds() - session->opened;
}

int host_is_hanging(const launch_session *session, const cJSON *layer, const layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, layer, look) > host_ready_timeout_milliseconds();
}

double host_restart_allowance(int ends) {
    return (double)host_ready_timeout_milliseconds() * (1 + ends);
}

static void await_end(double pid, double started) {
    double until = runtime_clock_milliseconds() + ENDING_MILLISECONDS;
    while (runtime_is_process(pid, started) && runtime_clock_milliseconds() < until) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
    }
}

int host_end_layer(const launch_session *session, const cJSON *layer, const layer_look *look) {
    const cJSON *start = start_of(session, layer);
    const cJSON *proof = look->record != NULL                                  ? look->record
                         : runtime_number_or_nan(start, "pid") == look->pid ? start
                                                                             : NULL;
    double pid = runtime_number_or_nan(proof, "pid");
    double started = runtime_number_or_nan(proof, "started");
    if (runtime_end_process(pid, started)) {
        await_end(pid, started);
    }
    return !isnan(pid) && !isnan(started) && !runtime_is_process(pid, started);
}

/** Ends the layer last seen as look for good, and removes what it left where it listened, as it no longer can. */
static void end_with_endpoint(const launch_session *session, const cJSON *wire, const cJSON *layer,
                              const layer_look *look) {
    const char *endpoint = runtime_layer_endpoint(wire, runtime_json_text(layer, "language"));
    if (host_end_layer(session, layer, look) && endpoint != NULL) {
        runtime_remove_endpoint(endpoint);
    }
}

static int is_repaired_elsewhere(const launch_session *session, const cJSON *wire, const cJSON *layer) {
    return runtime_repair_of(wire, runtime_json_text(layer, "language")) == RUNTIME_REPAIR_AGAIN &&
           runtime_is_held_by_others(session->context->state, host_layer_identity(layer), session->holder) != 0;
}

int host_end_hanging(const launch_session *session, const cJSON *wire) {
    int looked = 1;
    for (const cJSON *layer = session->layers->child->next; looked && layer != NULL; layer = layer->next) {
        layer_look look;
        looked = host_look_at_layer(session, host_layer_identity(layer), &look);
        if (looked && host_is_hanging(session, layer, &look) && !is_repaired_elsewhere(session, wire, layer)) {
            host_end_layer(session, layer, &look);
        }
        host_end_look(&look);
    }
    return looked;
}

/** @implNote Under the launch lock, so no launch is about to join what is ended; one that forms the session meets it. */
void host_end_unready(launch_session *session) {
    runtime_session_place place = host_session_place(session);
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    const cJSON *layer = NULL;
    spisor_lock *lock = session->layers->child == NULL
                            ? NULL
                            : host_lock_session(session, runtime_clock_milliseconds() + LOCK_MILLISECONDS, &refusal);
    cJSON *wire = lock == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    for (layer = lock == NULL ? NULL : session->layers->child; layer != NULL; layer = layer->next) {
        layer_look look;
        if (host_look_at_layer(session, host_layer_identity(layer), &look) && look.life == LAYER_STARTING &&
            runtime_is_held_by_others(session->context->state, host_layer_identity(layer), 0) == 0) {
            end_with_endpoint(session, wire, layer, &look);
        }
        host_end_look(&look);
    }
    spisor_unlock(lock);
    cJSON_Delete(wire);
    cJSON_Delete(refusal);
}
