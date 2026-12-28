#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_hanging.h"

#include <math.h>
#include <stdio.h>

#include "alive_stamp.h"
#include "file_times.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "processes_ready.h"
#include "ready_timeout.h"
#include "session_endpoint.h"
#include "session_forming.h"
#include "session_repairs.h"
#include "session_wire.h"
#include "thread.h"

#define LOCK_MILLISECONDS 1000
#define LONGEST_ENDING_MILLISECONDS 60000
/** How many times as long as a window waits for a layer that layer may take before it is ended. */
#define WAITS_BEFORE_STUCK 6
/** The same for one that waits for it: not at the first, as one that starts later is not connected to it any more. */
#define WAITS_BEFORE_OVERDUE 2
#define LEAVING_POLL_MILLISECONDS 25

static double lateness_milliseconds(int is_stuck) {
    return (double)runtime_ready_timeout_milliseconds() * (is_stuck ? WAITS_BEFORE_STUCK : 1);
}

/** How long ago this launch first found trouble with the process that was looked at. */
static double known_for(const launch_session *session, const char *trouble, const runtime_layer_look *look) {
    char name[96];
    double now = runtime_clock_milliseconds();
    snprintf(name, sizeof name, "%s %.0f %.17g", trouble, runtime_process_of(look), look->started);
    double met = runtime_number_or_nan(session->met, name);
    if (isnan(met)) {
        (void)cJSON_AddNumberToObject(session->met, name, now);
    }
    return isnan(met) ? 0 : now - met;
}

/** @implNote Where the clock was set back the process starts in a time to come, so its time counts from then on. */
static double starting_for(const launch_session *session, const runtime_layer_look *look) {
    double age = runtime_now_milliseconds() - look->since;
    return age >= 0 ? age : known_for(session, "no age", look);
}

int runtime_outlives_end(const launch_session *session, const runtime_layer_look *look) {
    return !runtime_end_looked_at(look) && look->started > 0 &&
           known_for(session, "no end", look) < LONGEST_ENDING_MILLISECONDS;
}

int runtime_is_late(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > lateness_milliseconds(0);
}

int runtime_is_overdue(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > WAITS_BEFORE_OVERDUE * lateness_milliseconds(0);
}

int runtime_is_stuck(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > lateness_milliseconds(1);
}

void runtime_describe_lateness(int is_stuck, char *text, size_t capacity) {
    snprintf(text, capacity, "was not ready within %g seconds", lateness_milliseconds(is_stuck) / 1000.0);
}

/** Ends the layer last seen as look and removes what it leaves behind, as it no longer can. */
static void end_whole(const launch_session *session, const cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    const char *endpoint = runtime_layer_endpoint(wire, runtime_json_text(layer, "language"));
    if (!runtime_end_looked_at(look)) {
        return;
    }
    runtime_withdraw_ready(session->place->state, runtime_layer_identity(layer), runtime_process_of(look));
    if (endpoint != NULL) {
        runtime_remove_endpoint(endpoint);
    }
}

/** Whether the layer last seen as look has its holders name nobody and runs on, ending its plugins or hanging. */
static int is_leaving(const runtime_layer_look *look) {
    return look->life == LAYER_SILENT && look->is_leaving &&
           runtime_is_process(runtime_process_of(look), look->started);
}

int runtime_is_to_leave_in_peace(const launch_session *session, const runtime_layer_look *look) {
    return is_leaving(look) && known_for(session, "leaving", look) < RUNTIME_LEAVING_MILLISECONDS;
}

static int has_had_time_to_leave(const launch_session *session, const runtime_layer_look *look) {
    return is_leaving(look) && !runtime_is_to_leave_in_peace(session, look);
}

/** @implNote Every layer is asked, so the time of all counts from the first look and not one after the other. */
static int is_any_still_leaving(const launch_session *session) {
    const cJSON *layer;
    int leaving = 0;
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_layer_look look;
        int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        leaving += looked && runtime_is_to_leave_in_peace(session, &look);
        runtime_end_look(&look);
    }
    return leaving;
}

void runtime_tell_who_leaves(const launch_session *session, double since, const char *way_out, cJSON *told) {
    const cJSON *layer;
    if (runtime_clock_milliseconds() - since < RUNTIME_SILENT_WAIT_MILLISECONDS) {
        return;
    }
    cJSON_ArrayForEach(layer, session->layers) {
        const char *language = runtime_json_text(layer, "language");
        runtime_layer_look look;
        int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        if (looked && runtime_is_to_leave_in_peace(session, &look) && !cJSON_HasObjectItem(told, language) &&
            cJSON_AddTrueToObject(told, language) != NULL) {
            runtime_tell_of_leaving(session, layer, look.record, way_out);
        }
        runtime_end_look(&look);
    }
}

/** @implNote Without the launch lock, so a window opened meanwhile does not wait for what it has no use for. */
static void give_time_to_leave(const launch_session *session) {
    double since = runtime_clock_milliseconds();
    double until = since + 2 * RUNTIME_LEAVING_MILLISECONDS;
    cJSON *told = cJSON_CreateObject();
    while (!runtime_asks_to_stop(session->caller, RUNTIME_WAIT_LEAVING) &&
           runtime_is_session_held_by_others(session) == 0 &&
           is_any_still_leaving(session) && runtime_clock_milliseconds() < until) {
        runtime_tell_who_leaves(session, since, "ends the wait and leaves it to itself", told);
        runtime_pause_milliseconds(LEAVING_POLL_MILLISECONDS);
    }
    cJSON_Delete(told);
}

int runtime_end_starting(const launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    int ended = 1;
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_layer_look look;
        ended = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) && ended;
        if (look.life == LAYER_STARTING || (look.life == LAYER_SILENT && look.is_last_started) ||
            has_had_time_to_leave(session, &look)) {
            end_whole(session, wire, layer, &look);
        }
        runtime_end_look(&look);
    }
    return ended;
}

/**
 * @implNote Under the launch lock, so no launch is about to join what is ended; one that forms the session meets it.
 */
void runtime_end_unready(launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    give_time_to_leave(session);
    spisor_lock *lock = session->layers->child == NULL
                            ? NULL
                            : runtime_lock_session(session, runtime_clock_milliseconds() + LOCK_MILLISECONDS, &refusal);
    if (lock != NULL && runtime_is_session_held_by_others(session) == 0) {
        cJSON *wire = runtime_session_wire(&place, &out_of_memory);
        runtime_end_starting(session, wire);
        cJSON_Delete(wire);
    }
    spisor_unlock(lock);
    cJSON_Delete(refusal);
}
