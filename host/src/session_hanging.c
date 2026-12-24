#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_hanging.h"

#include <math.h>
#include <stdio.h>

#include "alive_stamp.h"
#include "file_times.h"
#include "json_members.h"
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

static double lateness_milliseconds(int is_stuck) {
    return (double)host_ready_timeout_milliseconds() * (is_stuck ? WAITS_BEFORE_STUCK : 1);
}

/** How long ago this launch first found trouble with the process that was looked at. */
static double known_for(const launch_session *session, const char *trouble, const runtime_layer_look *look) {
    char name[48];
    double now = runtime_clock_milliseconds();
    snprintf(name, sizeof name, "%s %.0f", trouble, host_process_of(look));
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

int host_outlives_end(const launch_session *session, const runtime_layer_look *look) {
    return !host_end_looked_at(look) && look->started > 0 &&
           known_for(session, "no end", look) < LONGEST_ENDING_MILLISECONDS;
}

int host_is_late(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > lateness_milliseconds(0);
}

int host_is_overdue(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > WAITS_BEFORE_OVERDUE * lateness_milliseconds(0);
}

int host_is_stuck(const launch_session *session, const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && starting_for(session, look) > lateness_milliseconds(1);
}

void host_describe_lateness(int is_stuck, char *text, size_t capacity) {
    snprintf(text, capacity, "was not ready within %g seconds", lateness_milliseconds(is_stuck) / 1000.0);
}

/** Ends the layer last seen as look and removes what it leaves behind, as it no longer can. */
static void end_whole(const launch_session *session, const cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    const char *endpoint = runtime_layer_endpoint(wire, runtime_json_text(layer, "language"));
    if (!host_end_looked_at(look)) {
        return;
    }
    runtime_withdraw_ready(session->context->state, host_layer_identity(layer), host_process_of(look));
    if (endpoint != NULL) {
        runtime_remove_endpoint(endpoint);
    }
}

int host_end_starting(const launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    int ended = 1;
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_layer_look look;
        ended = runtime_look_at_layer(session->context->state, host_layer_identity(layer), &look) && ended;
        if (look.life == LAYER_STARTING || (look.life == LAYER_SILENT && look.is_last_started)) {
            end_whole(session, wire, layer, &look);
        }
        runtime_end_look(&look);
    }
    return ended;
}

/** @implNote Under the launch lock, so no launch is about to join what is ended; one that forms the session meets it. */
void host_end_unready(launch_session *session) {
    runtime_session_place place = host_session_place(session);
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    spisor_lock *lock = session->layers->child == NULL
                            ? NULL
                            : host_lock_session(session, runtime_clock_milliseconds() + LOCK_MILLISECONDS, &refusal);
    if (lock != NULL && host_is_held_by_others(session) == 0) {
        cJSON *wire = runtime_session_wire(&place, &out_of_memory);
        host_end_starting(session, wire);
        cJSON_Delete(wire);
    }
    spisor_unlock(lock);
    cJSON_Delete(refusal);
}
