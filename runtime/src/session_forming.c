#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "record_head.h"
#include "session_forming.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cache_folders.h"
#include "refusal_json.h"
#include "file_times.h"
#include "holders.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "processes.h"
#include "processes_holders.h"
#include "ready_timeout.h"
#include "session_ending.h"
#include "session_entry.h"
#include "session_hanging.h"
#include "session_list.h"
#include "session_repairs.h"
#include "spisor/file.h"

#define POLL_MILLISECONDS 10
/** How long a launch gives layers that run without having said so to say it, as they do once a machine woke. */
#define WAKING_MILLISECONDS 3000.0
/** How long a layer whose end failed a launch is given to be seen ended. */
#define ENDING_MILLISECONDS 1000
/**
 * What a front door may take to ask one layer after the other: 5 seconds each for a connection, 5 for its own check.
 */
#define ASKING_MILLISECONDS 10000.0
#define NOT_READY_FIX "try the launch again; if the session host keeps failing to start, turn off the plugins the settings enable"

/** How far a layer has to have come for a wait to end. */
typedef enum layer_goal { GOAL_PLANNED, GOAL_READY } layer_goal;

/** How a look found a layer the session waits for. */
typedef enum layer_arrival { ARRIVAL_AWAITED, ARRIVAL_DONE, ARRIVAL_FAILED } layer_arrival;

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static const char *language_of(const cJSON *layer) {
    return runtime_json_text(layer, "language");
}

int runtime_is_stopping(launch_session *session) {
    spisor_mutex_lock(&session->lock);
    int stopping = session->stopping;
    spisor_mutex_unlock(&session->lock);
    return stopping || runtime_asks_to_stop(session->caller, RUNTIME_WAIT_OPENING);
}

static double pid_of(const launch_session *session, const cJSON *layer) {
    const cJSON *pid = member(session->pids, runtime_layer_identity(layer));
    return cJSON_IsNumber(pid) ? pid->valuedouble : 0;
}

static int keep_pid(launch_session *session, const cJSON *layer, double pid) {
    cJSON *kept = cJSON_GetObjectItemCaseSensitive(session->pids, runtime_layer_identity(layer));
    if (kept != NULL) {
        (void)cJSON_SetNumberValue(kept, pid);
        return 1;
    }
    return cJSON_AddNumberToObject(session->pids, runtime_layer_identity(layer), pid) != NULL;
}

/** Keeps that this launch started layer; 0 when memory runs out. */
static int keep_start(launch_session *session, const cJSON *layer) {
    const char *identity = runtime_layer_identity(layer);
    return member(session->started, identity) != NULL || cJSON_AddTrueToObject(session->started, identity) != NULL;
}

static int is_left_out(const launch_session *session, const cJSON *layer) {
    return member(session->left_out, runtime_layer_identity(layer)) != NULL;
}

double runtime_forming_milliseconds(const launch_session *session) {
    int layers = cJSON_GetArraySize(session->layers);
    return (double)runtime_ready_timeout_milliseconds() * (layers < 1 ? 1 : layers);
}

/** The refusal parts make, its fix naming where the plugins write what went wrong. */
static cJSON *unready_refusal(const launch_session *session, const char *const *parts, size_t count) {
    const char *fix[3] = {NOT_READY_FIX "; what they wrote is in the newest file under ", session->home, "/logs"};
    char *whole = session->home == NULL ? NULL : spisor_joined_text(fix, 3);
    cJSON *refusal = spisor_refusal_json(parts, count, whole == NULL ? NOT_READY_FIX : whole);
    spisor_memory_release(whole);
    return refusal;
}

static cJSON *timeout_refusal(const launch_session *session, const char *host_id) {
    char seconds[32];
    snprintf(seconds, sizeof seconds, "%g", runtime_forming_milliseconds(session) / 1000.0);
    const char *parts[5] = {"the session host of ", host_id, " did not become ready within ", seconds, " seconds"};
    return unready_refusal(session, parts, 5);
}

/** The refusal of a launch whose front door alone was not ready, milliseconds after the last layer beside it was. */
static cJSON *front_door_refusal(const launch_session *session, double milliseconds) {
    char seconds[32];
    snprintf(seconds, sizeof seconds, "%g", rint(milliseconds / 1000.0));
    const char *parts[5] = {"the front door of ", session->loader_id, " did not become ready within ", seconds,
                            " seconds, though it waited for no other layer any more"};
    return unready_refusal(session, parts, 5);
}

static cJSON *lock_refusal(const launch_session *session, const char *path, int waited) {
    const char *busy[3] = {"another launch of ", session->loader_id, " is still starting its layers"};
    const char *unusable[2] = {"the launch lock could not be taken at ", path};
    return waited ? spisor_refusal_json(busy, 3, "try the launch again once that one has started its application")
                  : spisor_refusal_json(unusable, 2, "check that SPISOR_STATE names a writable folder, then try again");
}

static void tell_of_other_launch(const launch_session *session, double milliseconds) {
    char seconds[32];
    snprintf(seconds, sizeof seconds, "%.0f", ceil(milliseconds / 1000));
    const char *parts[5] = {"spisor: waiting for another launch of ", session->loader_id,
                            " to start its plugins, up to ", seconds, " seconds; Ctrl+C ends this start"};
    runtime_tell_for_now(session, parts, 5);
}

/**
 * Tries for the lock at path until deadline, telling the user after a second when it tells: SPISOR_NONE when another
 * launch held it all that time.
 */
static spisor_status take_lock(launch_session *session, const char *path, double deadline, int tells,
                               spisor_lock **lock) {
    double since = runtime_clock_milliseconds();
    spisor_status status = spisor_try_lock_file(path, lock);
    while (status == SPISOR_NONE && runtime_clock_milliseconds() < deadline && !runtime_is_stopping(session)) {
        if (tells && runtime_clock_milliseconds() - since >= RUNTIME_SILENT_WAIT_MILLISECONDS) {
            tell_of_other_launch(session, deadline - runtime_clock_milliseconds());
            tells = 0;
        }
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        status = spisor_try_lock_file(path, lock);
    }
    return status;
}

static spisor_lock *lock_session(launch_session *session, double deadline, int tells, cJSON **refusal) {
    char *problem = NULL;
    char *folder = runtime_processes_folder(session->place->state);
    char *path = runtime_holders_path(session->place->state, session->loader_id, RUNTIME_LAUNCH_LOCK_EXTENSION,
                                      &problem);
    spisor_lock *lock = NULL;
    spisor_status status = folder == NULL || path == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    if (status == SPISOR_OK) {
        status = take_lock(session, path, deadline, tells, &lock);
    }
    if (status == SPISOR_NONE || status == SPISOR_REFUSED) {
        *refusal = lock_refusal(session, path, status == SPISOR_NONE);
    }
    spisor_memory_release(problem);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return lock;
}

spisor_lock *runtime_lock_session(launch_session *session, double deadline, cJSON **refusal) {
    return lock_session(session, deadline, 0, refusal);
}

int runtime_join_layers(launch_session *session, double holder, cJSON **refusal) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        int out_of_memory = 0;
        double pid = 0;
        runtime_processes_join(session->place->state, runtime_layer_identity(layer), holder, &pid, &out_of_memory,
                               refusal);
        if (*refusal != NULL && layer != session->layers->child) {
            cJSON_Delete(*refusal);
            *refusal = NULL;
            pid = 0;
            session->is_unheld = 1;
        }
        if (out_of_memory || *refusal != NULL || !keep_pid(session, layer, pid)) {
            return 0;
        }
    }
    return 1;
}

/**
 * Sets *pid to the process of layer that a new one takes the place of, 0 for none; 0 when memory runs out.
 *
 * @implNote One that hangs in its start could not be joined, and is ended then rather than left beside the new one.
 */
static int find_replaced(const launch_session *session, const cJSON *layer, double *pid) {
    runtime_session_place place = runtime_place_of_session(session);
    runtime_layer_look look = {.life = LAYER_NONE, .started = NAN, .since = NAN};
    int out_of_memory = 0;
    *pid = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    int found = !out_of_memory && runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    if (found) {
        double joined = pid_of(session, layer);
        int crosses = wire != NULL || member(look.record, "session") != NULL;
        int apart = crosses && !runtime_is_look_whole(&look, language_of(layer), wire);
        int is_outdated = look.life != LAYER_NEWER && joined == session->outdated;
        *pid = joined == 0 ? (runtime_is_stuck(&look) ? look.pid : 0) : apart || is_outdated ? joined : 0;
        runtime_end_look(&look);
    }
    cJSON_Delete(wire);
    return found;
}

int runtime_hold_layer(launch_session *session, const cJSON *layer, double replaced, cJSON **refusal) {
    const char *refused[1] = {runtime_json_text(layer, "refused")};
    if (refused[0] != NULL) {
        *refusal = spisor_refusal_json(refused, 1, runtime_json_text(layer, "fix"));
        return 0;
    }
    runtime_processes_hold_request request = {
        session->place->state,
        runtime_layer_identity(layer),
        session->holder,
        {runtime_json_text(layer, "executable"), member(layer, "arguments"), member(layer, "environment"),
         runtime_json_text(layer, "directory")},
        replaced};
    cJSON *held = runtime_processes_hold(&request, refusal);
    const cJSON *pid = member(held, "pid");
    int kept = cJSON_IsNumber(pid) && keep_pid(session, layer, pid->valuedouble) &&
               (!cJSON_IsTrue(member(held, "started")) || keep_start(session, layer));
    cJSON_Delete(held);
    return kept;
}

/**
 * Notes in the wire record, made when there is none, that layer stays away for text; 0 with *refusal or out of memory.
 */
static int record_away(const launch_session *session, const cJSON *layer, const char *text, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    if (wire == NULL && !out_of_memory) {
        wire = runtime_new_session_wire(refusal);
    }
    int recorded = wire != NULL && runtime_set_layer_away(wire, language_of(layer), RUNTIME_ABSENT_LEFT_OUT, text) &&
                   runtime_set_layer_why(wire, language_of(layer), "was not there when this session began") &&
                   runtime_write_session_wire(&place, wire, refusal);
    cJSON_Delete(wire);
    return recorded;
}

/** Has the session go on without layer, which came too late for it, as text says; 0 as record_away. */
static int leave_out(launch_session *session, const cJSON *layer, const char *text, cJSON **refusal) {
    cJSON *unreleased = NULL;
    int left = record_away(session, layer, text, refusal) &&
               cJSON_AddTrueToObject(session->left_out, runtime_layer_identity(layer)) != NULL;
    cJSON_Delete(runtime_processes_release(session->place->state, runtime_layer_identity(layer), session->holder,
                                           &unreleased));
    cJSON_Delete(unreleased);
    return left;
}

static cJSON *published_refusal(const cJSON *record) {
    const char *parts[1] = {runtime_json_text(record, "refused")};
    const char *fix = runtime_json_text(record, "fix");
    return spisor_refusal_json(parts, 1, fix == NULL ? NOT_READY_FIX : fix);
}

static cJSON *ended_refusal(const launch_session *session, const cJSON *layer) {
    const char *parts[5] = {"the ", language_of(layer), " layer of ", session->loader_id, " ended before it was ready"};
    return unready_refusal(session, parts, 5);
}

/** The refusal of a launch that waits for layer no longer, which the next attempt goes on without. */
static cJSON *lateness_refusal(const launch_session *session, const cJSON *layer) {
    char lateness[64];
    runtime_describe_lateness(0, lateness, sizeof lateness);
    const char *parts[6] = {"the ", language_of(layer), " layer of ", session->loader_id, " ", lateness};
    return unready_refusal(session, parts, 6);
}

static int is_late(const launch_session *session, const cJSON *layer) {
    runtime_layer_look look;
    int late = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) &&
               runtime_is_late(&look);
    runtime_end_look(&look);
    return late;
}

static int is_written_by(const cJSON *record, double pid) {
    const cJSON *writer = member(record, "pid");
    return cJSON_IsNumber(writer) && writer->valuedouble == pid;
}

static int is_at(const cJSON *record, layer_goal goal) {
    return record != NULL && (goal == GOAL_PLANNED || !cJSON_IsTrue(member(record, "planned")));
}

/** Leaves out a layer that came too late, or has the launch form the session anew when no other window is in it. */
static layer_arrival arrival_too_late(launch_session *session, const cJSON *layer, const char *text, cJSON **refusal) {
    int open = session->lateness == FORMED_ANEW ? 1 : runtime_is_open_elsewhere(session);
    session->lateness = open == 0 ? LATE_TO_FORM_ANEW : session->lateness;
    return open == 1 && leave_out(session, layer, text, refusal) ? ARRIVAL_DONE : ARRIVAL_FAILED;
}

/** Leaves out a layer no session can have until the plugins change, telling the user how. */
static layer_arrival arrival_apart(launch_session *session, const cJSON *layer, const cJSON *record, cJSON **refusal) {
    const char *fix = runtime_json_text(record, "fix");
    const char *parts[7] = {session->loader_id, " goes on without its ", language_of(layer), " layer: ",
                            runtime_json_text(record, "refused"), "; to have it, ", fix == NULL ? NOT_READY_FIX : fix};
    char *text = spisor_joined_text(parts, 7);
    int left = text != NULL && leave_out(session, layer, text, refusal);
    spisor_memory_release(text);
    return left ? ARRIVAL_DONE : ARRIVAL_FAILED;
}

/**
 * Looks at a layer the session waits for, leaving out one that came too late for the session that runs.
 *
 * @implNote The process is looked at before its record, so one that published and then ended is never read as mute.
 */
static layer_arrival arrival_of(launch_session *session, const cJSON *layer, layer_goal goal, cJSON **refusal) {
    int out_of_memory = 0;
    double pid = pid_of(session, layer);
    int alive = runtime_process_is_alive(pid);
    cJSON *record = runtime_read_ready_record(session->place->state, runtime_layer_identity(layer), &out_of_memory);
    const cJSON *own = is_written_by(record, pid) ? record : NULL;
    const char *refused = runtime_json_text(own, "refused");
    layer_arrival arrival = out_of_memory ? ARRIVAL_FAILED : is_at(own, goal) ? ARRIVAL_DONE : ARRIVAL_AWAITED;
    if (runtime_is_newer_running(own)) {
        arrival = ARRIVAL_FAILED;
        runtime_is_newer_session_running(session->place->state, session->loader_id, refusal);
    } else if (refused != NULL && cJSON_IsTrue(member(own, "stays"))) {
        arrival = arrival_apart(session, layer, own, refusal);
    } else if (refused != NULL && cJSON_IsTrue(member(own, "waits"))) {
        arrival = arrival_too_late(session, layer, refused, refusal);
    } else if (refused != NULL) {
        *refusal = published_refusal(own);
        arrival = ARRIVAL_FAILED;
    } else if (!alive && !out_of_memory) {
        *refusal = ended_refusal(session, layer);
        arrival = ARRIVAL_FAILED;
    } else if (arrival == ARRIVAL_AWAITED && layer != session->layers->child && is_late(session, layer)) {
        *refusal = lateness_refusal(session, layer);
        session->waited_enough = 1;
        arrival = ARRIVAL_FAILED;
    }
    cJSON_Delete(record);
    return arrival;
}

/**
 * Looks once at the first count layers: how many have not arrived at goal, *waited then the identity of the first, -1
 * with *refusal set when one refused or ended, or with it NULL when memory runs out.
 *
 * @implNote The last first, so an exporter's own refusal is reported before the importer's that names it.
 */
static int count_awaited(launch_session *session, int count, layer_goal goal, const char **waited, cJSON **refusal) {
    int awaited = 0;
    for (int index = count - 1; index >= 0; index--) {
        const cJSON *layer = cJSON_GetArrayItem(session->layers, index);
        layer_arrival arrival = is_left_out(session, layer) ? ARRIVAL_DONE : arrival_of(session, layer, goal, refusal);
        if (arrival == ARRIVAL_FAILED) {
            return -1;
        }
        if (arrival == ARRIVAL_AWAITED) {
            *waited = runtime_layer_identity(layer);
            awaited++;
        }
    }
    return awaited;
}

/** Whether a layer beside the front door is still starting, so the time was not the front door's alone. */
static int is_any_beside_starting(const launch_session *session) {
    for (const cJSON *layer = session->layers->child->next; layer != NULL; layer = layer->next) {
        runtime_layer_look look;
        if (is_left_out(session, layer)) {
            continue;
        }
        int starts = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) &&
                     look.life == LAYER_STARTING;
        runtime_end_look(&look);
        if (starts) {
            return 1;
        }
    }
    return 0;
}

static int is_front_door(const launch_session *session, const char *identity) {
    return identity != NULL && strcmp(identity, runtime_layer_identity(session->layers->child)) == 0;
}

/** What the front door may take once it waits for no other layer: to get ready itself and to ask each beside it. */
static double own_milliseconds(const launch_session *session) {
    return runtime_ready_timeout_milliseconds() + (cJSON_GetArraySize(session->layers) - 1) * ASKING_MILLISECONDS;
}

/** One wait for layers: when it is over, and since when the front door alone is waited for, NaN before. */
typedef struct layer_wait {
    double until;
    double alone_since;
} layer_wait;

/**
 * Gives a front door that alone is waited for from now on its own time, no matter how a later look finds the others.
 */
static void give_own_time(const launch_session *session, layer_wait *wait) {
    if (isnan(wait->alone_since)) {
        wait->alone_since = runtime_clock_milliseconds();
        wait->until = fmax(wait->until, wait->alone_since + own_milliseconds(session));
    }
}

/**
 * Waits until the first count layers arrived at goal, until deadline, or later where the front door then has not had
 * its own time since every layer beside it arrived; 1 once they did. In that time it can say which layer gave no
 * answer.
 */
static int await_layers(launch_session *session, int count, layer_goal goal, double deadline, cJSON **refusal) {
    layer_wait wait = {deadline, NAN};
    const char *waited = NULL;
    int awaited = 1;
    while (awaited > 0 && !runtime_is_stopping(session)) {
        awaited = count_awaited(session, count, goal, &waited, refusal);
        int is_alone = awaited == 1 && count > 1 && is_front_door(session, waited);
        if (is_alone && goal == GOAL_READY) {
            give_own_time(session, &wait);
        }
        if (awaited > 0 && runtime_clock_milliseconds() >= wait.until) {
            session->waited_out = 1;
            session->waited_enough = is_any_beside_starting(session);
            *refusal = is_alone && goal == GOAL_READY ? front_door_refusal(session, wait.until - wait.alone_since)
                                                      : timeout_refusal(session, waited);
            return 0;
        }
        if (awaited > 0) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return awaited == 0;
}

/**
 * Notes the end of the run before, unless that was done, and has the one of the run about to start noted whatever
 * record it leaves; 0 with *refusal set when layer has to pause or was given up for that end, or out of memory.
 *
 * @implNote A layer can end between the last look at it and its new start, which writes over the one record of that. A
 * run that ends before it wrote its first record leaves that of the run before, whose end was noted.
 */
static int expect_new_run(launch_session *session, const cJSON *layer, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    runtime_layer_look look;
    int expected = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) && !out_of_memory;
    if (expected && wire != NULL && layer != session->layers->child && look.life == LAYER_ENDED) {
        expected = runtime_note_with_front(session, wire, layer, refusal);
        int starts = runtime_repair_of(wire, language_of(layer)) == RUNTIME_REPAIR_NONE;
        expected = expected && (!starts || runtime_set_noted_run(wire, language_of(layer), 0)) &&
                   runtime_write_session_wire(&place, wire, refusal);
        if (expected && !starts) {
            *refusal = ended_refusal(session, layer);
            expected = 0;
        }
    }
    runtime_end_look(&look);
    cJSON_Delete(wire);
    return expected;
}

/**
 * Whether layer runs all the same, so that this window alone goes on without holding it, noted for its next attempt: it
 * serves the others, and this one through their front door.
 */
static int is_left_unheld(launch_session *session, const cJSON *layer) {
    const char *identity = runtime_layer_identity(layer);
    runtime_layer_look look;
    int runs = layer != session->layers->child && runtime_look_at_layer(session->place->state, identity, &look) &&
               (look.life == LAYER_READY || look.life == LAYER_STARTING);
    if (layer != session->layers->child) {
        runtime_end_look(&look);
    }
    session->waited_enough = session->waited_enough || runs;
    return runs && (member(session->unheld, identity) != NULL || cJSON_AddTrueToObject(session->unheld, identity) != NULL);
}

/**
 * Has the next attempt go on without layer, whose program could not be started for *refusal; always 0, for the attempt
 * that met it, with *refusal then NULL when memory runs out.
 */
static int leave_out_unstartable(launch_session *session, const cJSON *layer, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *unnoted = NULL;
    cJSON *wire = layer == session->layers->child || *refusal == NULL ? NULL
                                                                     : runtime_session_wire(&place, &out_of_memory);
    if (out_of_memory || (wire != NULL && (!runtime_note_unstartable(session, wire, layer, *refusal, &unnoted) ||
                                           !runtime_write_session_wire(&place, wire, &unnoted)))) {
        cJSON_Delete(*refusal);
        *refusal = unnoted;
    }
    cJSON_Delete(wire);
    return 0;
}

/** When the process that a new one takes the place of started, if it is still starting itself; 0 for any other. */
static double start_of_unready(const launch_session *session, const cJSON *layer, double replaced) {
    runtime_layer_look look = {.life = LAYER_NONE, .started = NAN, .since = NAN};
    int looked = replaced != 0 && runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    double started = looked && look.life == LAYER_STARTING && look.pid == replaced && look.started > 0 ? look.started : 0;
    runtime_end_look(&look);
    return started;
}

/**
 * Ends the replaced process that started then, unless it got ready since.
 *
 * @implNote It serves nobody yet, and may look only once a layer answered it whether it was replaced, for all of which
 * time the new one waits for its end.
 */
static void end_unready(const launch_session *session, const cJSON *layer, double replaced, double started) {
    int out_of_memory = 0;
    if (started == 0) {
        return;
    }
    cJSON *record = runtime_read_ready_record(session->place->state, runtime_layer_identity(layer), &out_of_memory);
    if (!out_of_memory && !(is_written_by(record, replaced) && is_at(record, GOAL_READY))) {
        runtime_layer_look replaced_look = {.life = LAYER_STARTING, .pid = replaced, .started = started, .since = NAN};
        runtime_end_looked_at(&replaced_look);
    }
    cJSON_Delete(record);
}

/** Holds layer in the place of whatever runs it wrongly; 0 with *refusal set or out of memory. */
static int hold_in_place(launch_session *session, const cJSON *layer, cJSON **refusal) {
    double replaced = 0;
    if (!find_replaced(session, layer, &replaced) || !expect_new_run(session, layer, refusal)) {
        return 0;
    }
    double started = start_of_unready(session, layer, replaced);
    if (!runtime_hold_layer(session, layer, replaced, refusal)) {
        return !is_left_unheld(session, layer) && leave_out_unstartable(session, layer, refusal);
    }
    end_unready(session, layer, replaced, started);
    return 1;
}

/** Holds every layer from the first-th on that is not left out, each once the one before has planned its run. */
static int hold_layers(launch_session *session, int first, double deadline, cJSON **refusal) {
    int count = cJSON_GetArraySize(session->layers);
    int held = 1;
    for (int index = 0; held && index < count; index++) {
        const cJSON *layer = cJSON_GetArrayItem(session->layers, index);
        held = is_left_out(session, layer) ||
               ((index < first || hold_in_place(session, layer, refusal)) &&
                (count == 1 || await_layers(session, index + 1, GOAL_PLANNED, deadline, refusal)));
    }
    return held;
}

/** Reads from the wire record which layers the session goes on without; 0 when memory runs out. */
static int read_left_out(launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    cJSON *left_out = out_of_memory ? NULL : cJSON_CreateObject();
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        int is_out = runtime_repair_of(wire, language_of(layer)) != RUNTIME_REPAIR_NONE ||
                     member(session->unheld, runtime_layer_identity(layer)) != NULL;
        if (left_out != NULL && is_out &&
            cJSON_AddTrueToObject(left_out, runtime_layer_identity(layer)) == NULL) {
            cJSON_Delete(left_out);
            left_out = NULL;
        }
    }
    cJSON_Delete(wire);
    if (left_out != NULL) {
        cJSON_Delete(session->left_out);
        session->left_out = left_out;
    }
    return left_out != NULL;
}

static int form_layers_from(launch_session *session, int first, double deadline, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    return (cJSON_GetArraySize(session->layers) < 2 || runtime_settle_session_wire(&place, NULL, refusal)) &&
           read_left_out(session) && hold_layers(session, first, deadline, refusal);
}

int runtime_form_layers(launch_session *session, double deadline, cJSON **refusal) {
    return form_layers_from(session, 0, deadline, refusal);
}

int runtime_form_beside_front(launch_session *session, double deadline, cJSON **refusal) {
    return form_layers_from(session, 1, deadline, refusal);
}

/** Whether the layer looked at runs and wrote no record yet, as one whose launch failed before it planned its run. */
static int is_unplanned(const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && look->record == NULL;
}

/** Whether any layer runs and wrote no record yet; -1 when memory runs out. */
static int is_any_unplanned(const launch_session *session) {
    const cJSON *layer;
    int unplanned = 0;
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_layer_look look;
        int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        unplanned = unplanned || is_unplanned(&look);
        runtime_end_look(&look);
        if (!looked) {
            return -1;
        }
    }
    return unplanned;
}

/**
 * Has every layer that was started before this launch held the lock plan its run, or end; 0 when memory runs out.
 *
 * @implNote Until it does nobody can tell which endpoint it took, so whether it belongs to the session formed now.
 */
static int await_plans(launch_session *session) {
    double until = runtime_clock_milliseconds() + runtime_ready_timeout_milliseconds();
    int unplanned = is_any_unplanned(session);
    while (unplanned == 1 && runtime_clock_milliseconds() < until && !runtime_is_stopping(session)) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        unplanned = is_any_unplanned(session);
    }
    return unplanned >= 0;
}

/**
 * Whether any layer is waited for that runs without saying so: one that is leaving until it has had its time, any other
 * while it may still be waking, and ended after that; -1 when memory runs out.
 */
static int is_any_silent(const launch_session *session, int may_wake) {
    const cJSON *layer;
    int silent = 0;
    cJSON_ArrayForEach(layer, session->layers) {
        runtime_layer_look look;
        int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        int is_silent = looked && look.life == LAYER_SILENT;
        int is_awaited = is_silent && (runtime_is_to_leave_in_peace(session, &look) || (may_wake && !look.is_leaving));
        silent = !looked ? -1 : silent || is_awaited;
        if (is_silent && !is_awaited) {
            runtime_end_looked_at(&look);
        }
        runtime_end_look(&look);
        if (silent < 0) {
            return -1;
        }
    }
    return silent;
}

/**
 * Gives layers that run without having said so the time to, or to end when they are leaving, and ends those that then
 * have done neither; 0 out of memory, or when the user stops the launch, which then starts nothing that would be taken
 * for the layer that still leaves. *deadline is put off by as long as it waited, as the layers started next need their
 * time.
 *
 * @implNote On a machine that just woke every layer's last word is old, and one taken for ended would be replaced under
 * the windows it serves. One that leaves may be saving what its plugins hold.
 */
static int await_silent(launch_session *session, double *deadline) {
    double since = runtime_clock_milliseconds();
    int silent = is_any_silent(session, 1);
    cJSON *told = cJSON_CreateObject();
    while (silent == 1 && !runtime_is_stopping(session)) {
        runtime_tell_who_leaves(session, since, "ends this start", told);
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        silent = is_any_silent(session, runtime_clock_milliseconds() - since < WAKING_MILLISECONDS);
    }
    cJSON_Delete(told);
    *deadline += runtime_clock_milliseconds() - since;
    return silent >= 0 && !runtime_is_stopping(session);
}

/** The launch lock, waited for as long as another launch may take that gives a leaving layer its time first. */
static spisor_lock *lock_to_form(launch_session *session, double *deadline, cJSON **refusal) {
    double since = runtime_clock_milliseconds();
    spisor_lock *lock = lock_session(session, *deadline + RUNTIME_LEAVING_MILLISECONDS, 1, refusal);
    *deadline += fmin(runtime_clock_milliseconds() - since, RUNTIME_LEAVING_MILLISECONDS);
    return lock;
}

static int runs_any(const launch_session *session) {
    const cJSON *pid;
    cJSON_ArrayForEach(pid, session->pids) {
        if (pid->valuedouble != 0) {
            return 1;
        }
    }
    return 0;
}

int runtime_has_new_end(const launch_session *session, const cJSON *wire) {
    int ended = 0;
    int looked = 1;
    for (const cJSON *layer = session->layers->child->next; looked && layer != NULL; layer = layer->next) {
        runtime_layer_look look;
        looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        ended = ended || (looked && runtime_repair_of(wire, language_of(layer)) == RUNTIME_REPAIR_NONE &&
                          (runtime_is_end_new(wire, layer, &look) ||
                           runtime_silence_of(session, layer, &look) != LAYER_ANSWERED));
        runtime_end_look(&look);
    }
    return looked ? ended : -1;
}

/** Whether the run that wrote record connects where one of the layers wire leaves out listened. */
static int imports_what_is_left_out(const launch_session *session, const cJSON *wire, const cJSON *record) {
    const cJSON *import;
    cJSON_ArrayForEach(import, member(member(record, "session"), "imports")) {
        for (const cJSON *layer = session->layers->child->next; layer != NULL; layer = layer->next) {
            const char *endpoint = runtime_json_text(member(wire, "endpoints"), language_of(layer));
            if (runtime_repair_of(wire, language_of(layer)) != RUNTIME_REPAIR_NONE && endpoint != NULL &&
                cJSON_IsString(import) && strcmp(import->valuestring, endpoint) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

int runtime_starts_in_vain(const launch_session *session, const cJSON *wire, const runtime_layer_look *look) {
    return look->life != LAYER_STARTING                              ? 0
           : imports_what_is_left_out(session, wire, look->record) ? 1
                                                                     : runtime_has_new_end(session, wire);
}

/**
 * Counts the end of a front door that others hold and this launch starts anew, unless that was done, another layer's end
 * is why or it said why it refused, and ends the pause it was to be started after; 0 when memory runs out.
 *
 * @implNote The run about to start writes over the one record of that end, and as long as the time a pause is over stands,
 * the next end passes for counted.
 */
static int note_front_door(const launch_session *session, cJSON *wire) {
    const cJSON *front = session->layers->child;
    runtime_layer_look look;
    int noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(front), &look);
    int has_ended = noted && look.life == LAYER_ENDED;
    int is_new = noted && runtime_is_end_new(wire, front, &look) && runtime_json_text(look.record, "refused") == NULL;
    int another = is_new ? runtime_has_new_end(session, wire) : 0;
    noted = noted && another >= 0 && (!is_new || another || runtime_note_end(session, wire, front, &look) > 0);
    runtime_end_look(&look);
    return noted && (!has_ended || runtime_set_layer_back(wire, language_of(front), 0));
}

static int has_front_door_ended(const launch_session *session) {
    runtime_layer_look look;
    int has_ended = runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &look) &&
                    look.life == LAYER_ENDED;
    runtime_end_look(&look);
    return has_ended;
}

/** note_front_door for a session of one layer, which has no wire record before an end is counted; 0 as begin_anew. */
static int note_front_door_alone(const launch_session *session, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    if (runtime_is_session_held_by_others(session) != 1 || !has_front_door_ended(session)) {
        return 1;
    }
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    wire = wire != NULL || out_of_memory ? wire : runtime_new_session_wire(refusal);
    int noted = wire != NULL && note_front_door(session, wire) && runtime_write_session_wire(&place, wire, refusal);
    cJSON_Delete(wire);
    return noted;
}

/**
 * Notes in wire what ended of a session a launch joins; 0 with *refusal set or out of memory.
 *
 * @implNote A front door that is still starting when a layer it waits for ends connects to nothing, so it is replaced.
 */
static int note_what_ended(launch_session *session, cJSON *wire, cJSON **refusal) {
    const cJSON *front = cJSON_GetArrayItem(session->layers, 0);
    runtime_layer_look look;
    int noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(front), &look);
    int stays = noted && runtime_is_look_whole(&look, language_of(front), wire);
    int connected = look.life == LAYER_READY;
    int lost = stays ? runtime_starts_in_vain(session, wire, &look) : 0;
    session->outdated = lost == 1 ? look.pid : session->outdated;
    stays = stays && !lost;
    noted = noted && lost >= 0;
    runtime_end_look(&look);
    if (stays) {
        runtime_forget_silences(session, wire);
    }
    for (const cJSON *layer = front->next; noted && layer != NULL; layer = layer->next) {
        noted = !stays      ? runtime_note_with_front(session, wire, layer, refusal)
                : connected ? runtime_note_at_launch(session, wire, layer, refusal)
                            : 1;
    }
    return noted;
}

/**
 * Has the session go on without what failed the launch before, and without a front door that waits for it; 0 as above.
 */
static int leave_out_what_failed(launch_session *session, cJSON *wire, cJSON **refusal) {
    runtime_layer_look look;
    int left = runtime_note_failed_launch(session, wire, refusal) &&
               runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &look);
    if (left) {
        session->outdated = runtime_starts_in_vain(session, wire, &look) == 1 ? look.pid : session->outdated;
        runtime_end_look(&look);
    }
    return left;
}

/** Whether the session goes on without any of its layers, which one formed anew would have. */
static int is_anything_away(const launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        if (runtime_repair_of(wire, language_of(layer)) != RUNTIME_REPAIR_NONE) {
            return 1;
        }
    }
    return 0;
}

/**
 * Notes what ended of a session no window is in, then forgets it but for how often its layers ended, so each is started
 * once more; what still runs of it is replaced. 0 as note_what_ended.
 */
static int begin_anew(launch_session *session, cJSON *wire, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    if (wire != NULL && (!runtime_note_failed_launch(session, wire, refusal) ||
                         !runtime_write_session_wire(&place, wire, refusal))) {
        return 0;
    }
    session->outdated = pid_of(session, session->layers->child);
    return runtime_forget_session_wire(&place, refusal);
}

/**
 * Begins the list of what the session runs, as this window is its first, and has the windows before lose their way in;
 * 0 with *refusal set or out of memory.
 */
static int begin_list(const launch_session *session, int *is_other, cJSON **refusal) {
    cJSON *argument = runtime_places_argument(session->place);
    int begun = argument != NULL &&
                runtime_begin_session_list(member(argument, "places"), session->loader_id, is_other, refusal) &&
                runtime_renew_entry(session->place->state, session->loader_id, refusal);
    cJSON_Delete(argument);
    return begun;
}

/**
 * Brings the wire record up to what a launch finds; 0 as note_what_ended.
 *
 * @implNote Layers stay for a moment after the last window closed, and between two runs none does though windows are
 * open, so who holds them, or is noted to be open without, tells whether this window is the first of a session. A
 * launch tried again goes on with its own. What still runs of a session before is replaced when that was to run other
 * plugins than this one.
 */
static int take_stock(launch_session *session, int is_again, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    int held = runtime_is_session_held_by_others(session);
    int open = runtime_is_open_elsewhere(session);
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    if (!is_again && held == 0 && !runtime_end_starting(session, wire)) {
        cJSON_Delete(wire);
        return 0;
    }
    int is_other = 0;
    if (!is_again && open == 0 && !begin_list(session, &is_other, refusal)) {
        cJSON_Delete(wire);
        return 0;
    }
    int is_over = !runs_any(session) || is_anything_away(session, wire) || is_other;
    int anew = open == 0 && (session->lateness == LATE_TO_FORM_ANEW || (!is_again && is_over));
    int taken = held >= 0 && open >= 0 && !out_of_memory;
    if (taken && anew) {
        session->lateness = session->lateness == LATE_TO_FORM_ANEW ? FORMED_ANEW : session->lateness;
        taken = begin_anew(session, wire, refusal);
    } else if (taken && wire != NULL) {
        taken = (held == 0 || note_front_door(session, wire)) &&
                (is_again ? leave_out_what_failed(session, wire, refusal) : note_what_ended(session, wire, refusal)) &&
                runtime_write_session_wire(&place, wire, refusal);
    }
    cJSON_Delete(wire);
    return taken;
}

/**
 * Ends the front door of a session nobody is in while it is still starting, and forgets that session but for how often
 * it ended; 0 as begin_anew.
 *
 * @implNote Its start is known only until another is noted, so nobody could end it after that. A time kept for its
 * repair is on a clock that begins anew with the machine, so it may lie days ahead.
 */
static int leave_nothing_of_before(const launch_session *session, int open, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int held = runtime_is_session_held_by_others(session);
    return held > 0 || (held == 0 && runtime_end_starting(session, NULL) &&
                        (open || runtime_forget_session_wire(&place, refusal)));
}

/** Forms or joins a session of one layer, or of none. */
static int form_alone(launch_session *session, int is_again, double deadline, cJSON **refusal) {
    const cJSON *front = cJSON_GetArrayItem(session->layers, 0);
    int is_other = 0;
    int open = runtime_is_open_elsewhere(session);
    int formed = open >= 0 && (front == NULL || is_again ||
                               (leave_nothing_of_before(session, open, refusal) &&
                                (open || begin_list(session, &is_other, refusal))));
    if (formed && is_other) {
        formed = runtime_join_layers(session, session->holder, refusal);
        session->outdated = pid_of(session, front);
    }
    return formed && (front == NULL || note_front_door_alone(session, refusal)) &&
           runtime_form_layers(session, deadline, refusal);
}

/**
 * Joins what lives of the session, then starts the rest of it.
 *
 * @implNote Nothing is touched beside a newer version's session, which is looked for once the lock keeps another launch
 * from forming one meanwhile.
 *
 * Joined first and settled after: a layer nobody holds may leave at any moment, so what lives is only known
 * once this launch holds it.
 */
static int form_session(launch_session *session, int is_again, double *deadline, cJSON **refusal) {
    int is_alone = cJSON_GetArraySize(session->layers) < 2;
    spisor_lock *lock = lock_to_form(session, deadline, refusal);
    int formed = lock != NULL &&
                 runtime_is_newer_session_running(session->place->state, session->loader_id, refusal) == 0 &&
                 await_silent(session, deadline) &&
                 (is_alone ? form_alone(session, is_again, *deadline, refusal)
                           : await_plans(session) && runtime_join_layers(session, session->holder, refusal) &&
                                 take_stock(session, is_again, refusal) &&
                                 runtime_form_layers(session, *deadline, refusal));
    session->outdated = 0;
    spisor_unlock(lock);
    return formed;
}

static cJSON *front_door_in(const cJSON *record) {
    const cJSON *front_door = member(record, "frontDoor");
    return cJSON_IsObject(front_door) ? cJSON_Duplicate(front_door, 1) : cJSON_CreateObject();
}

static void say_warnings(const launch_session *session, const cJSON *record) {
    const cJSON *warning;
    cJSON_ArrayForEach(warning, member(record, "warnings")) {
        const char *parts[2] = {"spisor: ", cJSON_IsString(warning) ? warning->valuestring : ""};
        runtime_say(session->caller, parts, 2, NULL);
    }
}

/** Reads what each ready layer published, how the front door is reached answered; NULL when memory runs out. */
static cJSON *read_published(launch_session *session, int warns) {
    cJSON *front_door = NULL;
    const cJSON *layer;
    if (cJSON_GetArraySize(session->layers) == 0) {
        return cJSON_CreateObject();
    }
    session->watched = 1;
    cJSON_ArrayForEach(layer, session->layers) {
        int out_of_memory = 0;
        cJSON *record = is_left_out(session, layer)
                            ? NULL
                            : runtime_read_ready_record(session->place->state, runtime_layer_identity(layer),
                                                        &out_of_memory);
        if (layer == session->layers->child && !out_of_memory) {
            front_door = front_door_in(record);
            session->is_front_missing = record == NULL || runtime_is_newer_running(record);
            session->asks_entry = cJSON_IsTrue(member(record, "asksEntry"));
        }
        if (warns) {
            say_warnings(session, record);
        }
        cJSON_Delete(record);
        if (out_of_memory || front_door == NULL) {
            cJSON_Delete(front_door);
            return NULL;
        }
    }
    return front_door;
}

cJSON *runtime_await_session(launch_session *session, int warns, double deadline, cJSON **refusal) {
    return await_layers(session, cJSON_GetArraySize(session->layers), GOAL_READY, deadline, refusal)
               ? read_published(session, warns)
               : NULL;
}

/**
 * Forms the session and waits for it whole, is_again set when this launch tried before.
 *
 * @implNote One deadline for every wait, the one for another launch's lock included, on a clock no change of the wall
 * clock moves. The layers wait for each other for as long as they are held, so it ends their waits too.
 */
static cJSON *launched(launch_session *session, int is_again, cJSON **refusal) {
    double deadline = runtime_clock_milliseconds() + runtime_forming_milliseconds(session);
    session->waited_enough = 0;
    return form_session(session, is_again, &deadline, refusal)
           ? runtime_await_session(session, 1, deadline, refusal) : NULL;
}

/** Whether a layer beside the front door failed by now, or was left out since this launch formed the session. */
static int has_any_failed(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    int can = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    for (const cJSON *layer = wire == NULL ? NULL : session->layers->child->next; layer != NULL; layer = layer->next) {
        runtime_layer_look look;
        int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        can = can || (looked && !is_left_out(session, layer) &&
                      (runtime_repair_of(wire, language_of(layer)) != RUNTIME_REPAIR_NONE ||
                       runtime_has_run_failed(session, wire, layer, &look)));
        runtime_end_look(&look);
    }
    cJSON_Delete(wire);
    return can;
}

static int has_front_door_refused(const launch_session *session) {
    runtime_layer_look look;
    runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &look);
    int refused = runtime_json_text(look.record, "refused") != NULL;
    runtime_end_look(&look);
    return refused;
}

/**
 * Whether a launch that failed can go on without what failed it. Which layer that is, the next attempt decides under
 * the lock, and it goes on with one that was late and got ready since.
 *
 * @implNote The front door hears of a layer's end by its connection, a moment before its process is seen to be gone, so
 * only its refusal is worth waiting for that.
 */
static int can_do_without(launch_session *session) {
    double until = runtime_clock_milliseconds() + ENDING_MILLISECONDS;
    int can = session->waited_enough || has_any_failed(session);
    while (!can && has_front_door_refused(session) && runtime_clock_milliseconds() < until &&
           !runtime_is_stopping(session)) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
        can = has_any_failed(session);
    }
    return can;
}

/**
 * Whether another window has layer started again and the session relies on it as soon as it is ready, which it is given
 * as long for as one this launch starts. One that ended before is on trial then, so it is not waited for.
 */
static int is_returning(const launch_session *session, const cJSON *wire, const cJSON *layer) {
    const char *language = language_of(layer);
    runtime_layer_look look;
    int ends = runtime_layer_ends(wire, language, runtime_now_milliseconds());
    int is_repaired = runtime_repair_of(wire, language) == RUNTIME_REPAIR_AGAIN && runtime_repair_probation(ends) == 0 &&
                      !(runtime_repair_time(wire, language, "asked") > runtime_clock_milliseconds()) &&
                      (isnan(runtime_repair_time(wire, language, "until")) ||
                       runtime_is_repair_kept(wire, language, runtime_clock_milliseconds()));
    int returning = is_repaired && runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) &&
                    !runtime_is_late(&look);
    if (is_repaired) {
        runtime_end_look(&look);
    }
    return returning;
}

static int is_any_returning(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    int out_of_memory = 0;
    int returning = 0;
    cJSON *wire = place.front_door == NULL ? NULL : runtime_session_wire(&place, &out_of_memory);
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        returning = returning || (wire != NULL && is_returning(session, wire, layer));
    }
    cJSON_Delete(wire);
    return returning;
}

/**
 * Gives the windows that are open the time to bring back a layer that ended, so this one has it for its first request.
 *
 * @implNote Without the launch lock, which they need for that. They keep the front door that runs until the layer is
 * ready, where one this launch replaced it by would answer nobody while it waits.
 */
static void await_returning(launch_session *session) {
    double until = session->opened + runtime_ready_timeout_milliseconds();
    while (runtime_is_session_held_by_others(session) == 1 && is_any_returning(session) &&
           runtime_clock_milliseconds() < until &&
           !runtime_is_stopping(session)) {
        runtime_pause_milliseconds(POLL_MILLISECONDS);
    }
}

/** Whether a newer version runs the session, beside which no further try helps. */
static int is_beside_newer(const launch_session *session) {
    cJSON *refusal = NULL;
    int is_newer = runtime_is_newer_session_running(session->place->state, session->loader_id, &refusal);
    cJSON_Delete(refusal);
    return is_newer != 0;
}

cJSON *runtime_launch_layers(launch_session *session, cJSON **refusal) {
    await_returning(session);
    cJSON *published = launched(session, 0, refusal);
    int tries = cJSON_GetArraySize(session->layers);
    while (published == NULL && tries-- >= 0 && !runtime_is_stopping(session) &&
           !is_beside_newer(session) &&
           (session->lateness == LATE_TO_FORM_ANEW ||
            (*refusal != NULL && cJSON_GetArraySize(session->layers) > 1 && can_do_without(session)))) {
        cJSON_Delete(*refusal);
        *refusal = NULL;
        published = launched(session, 1, refusal);
    }
    return published;
}
