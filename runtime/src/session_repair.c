#include "record_head.h"
#include "session_repair.h"

#include <math.h>
#include <string.h>

#include "allocation.h"
#include "refusal_json.h"
#include "config.h"
#include "file_times.h"
#include "starting_layers.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "open_requests.h"
#include "processes.h"
#include "ready_timeout.h"
#include "runtime/hosts.h"
#include "session_ending.h"
#include "session_forming.h"
#include "session_hanging.h"
#include "session_joining.h"
#include "session_repairs.h"
#include "session_windows.h"

#define WATCH_MILLISECONDS 1000.0
#define REPAIR_MILLISECONDS 100.0
/** How long a watch waits for the launch lock; past it, whoever holds it is at work on the session. */
#define LOCK_MILLISECONDS 2000.0
/** How many looks, WATCH_MILLISECONDS apart, find a layer that runs silent or apart before it counts as ended. */
#define LOOKS_BEFORE_ENDED 3
/**
 * How long a layer that is ready waits for whoever is connected to the front door, each from when it was first seen, as
 * the front door is replaced for the layer to join: what an application waits for one answer by default, so a
 * connection older than that is one it only keeps open.
 */
#define ANSWER_MILLISECONDS (10 * 60 * 1000.0)
/**
 * How long it waits at all, as clients that connect anew for each request and never pause would keep it out for ever.
 */
#define PAUSE_MILLISECONDS (20 * 60 * 1000.0)
/** What `said` keeps besides languages; no language has a space. */
#define UNREAD_SETTINGS "unread settings"
#define GIVEN_UP_FIX "close the application and start it again"

static const char *language_of(const cJSON *layer) {
    return runtime_json_text(layer, "language");
}

static const cJSON *front_of(const launch_session *session) {
    return cJSON_GetArrayItem(session->layers, 0);
}

static int runs(const runtime_layer_look *look) {
    return look->life == LAYER_STARTING || look->life == LAYER_READY;
}

double runtime_watch_milliseconds(const launch_session *session) {
    return session->repairing ? REPAIR_MILLISECONDS : WATCH_MILLISECONDS;
}

/** What one look at the whole session found: a layer to repair, or one that runs but silent or apart from the rest. */
typedef struct session_state {
    int broken;
    int doubtful;
} session_state;

/** Adds to found how layer stands; 0 when memory runs out. */
static int judge_layer(const launch_session *session, const cJSON *layer, const cJSON *wire, session_state *found) {
    runtime_repair_state state = runtime_repair_of(wire, language_of(layer));
    runtime_layer_look look;
    if (state != RUNTIME_REPAIR_NONE) {
        found->broken = found->broken || state == RUNTIME_REPAIR_AGAIN;
        return 1;
    }
    found->broken = found->broken || runtime_has_not_joined(session, wire, layer);
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    if (looked && !runtime_is_look_whole(&look, language_of(layer), wire)) {
        found->doubtful = found->doubtful || runs(&look) || look.life == LAYER_SILENT;
        found->broken = found->broken || look.life == LAYER_NONE || look.life == LAYER_ENDED;
    }
    found->broken =
        found->broken || (looked && layer != front_of(session) && runtime_is_late(session, &look));
    runtime_end_look(&look);
    return looked;
}

static int judge_session(const launch_session *session, const cJSON *wire, session_state *found) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        if (!judge_layer(session, layer, wire, found)) {
            return 0;
        }
    }
    return 1;
}

/** Counts looks that find a doubtful layer, one per WATCH_MILLISECONDS; whether there were enough in a row. */
static int is_doubt_settled(launch_session *session, int doubtful) {
    double now = runtime_clock_milliseconds();
    if (!doubtful) {
        session->doubtful_looks = 0;
    } else if (session->doubtful_looks == 0 || now - session->doubted >= WATCH_MILLISECONDS) {
        session->doubtful_looks++;
        session->doubted = now;
    }
    return session->doubtful_looks >= LOOKS_BEFORE_ENDED;
}

static int join_for_application(launch_session *session, cJSON **refusal) {
    return !runtime_is_application_running(session) || runtime_join_layers(session, session->application, refusal);
}

static void release_layers(const launch_session *session, double holder) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        cJSON *refusal = NULL;
        cJSON_Delete(runtime_processes_release(session->place->state, runtime_layer_identity(layer), holder, &refusal));
        cJSON_Delete(refusal);
    }
}

/** Tells the user of a layer that what, and the fix for it. */
static void tell_about_layer(const launch_session *session, const char *what, const char *fix) {
    const char *parts[3] = {"spisor: a layer of ", session->loader_id, what};
    runtime_tell_with_fix(session, parts, 3, fix);
}

static void tell_of_giving_up(const launch_session *session, const cJSON *refusal) {
    const char *message = runtime_json_text(refusal, "message");
    const char *fix = runtime_json_text(refusal, "fix");
    const char *parts[2] = {" ended and could not be started again, so this application lost its plugins: ",
                            message == NULL ? "spisor-host ran out of memory" : message};
    char *what = spisor_joined_text(parts, 2);
    tell_about_layer(session, what == NULL ? parts[0] : what,
                     fix == NULL ? "close other programs, then run the command again" : fix);
    spisor_memory_release(what);
}

/** Notes that this window stays open without holding a layer; 0 when that cannot be written or memory runs out. */
static int note_as_open(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    return runtime_note_open_window(&place, session->holder) &&
           (!runtime_is_application_running(session) || runtime_note_open_window(&place, session->application));
}

/** @implNote Noted before the holds go, so no launch finds the window closed; one that cannot be noted keeps them. */
static void give_up(launch_session *session, const cJSON *refusal) {
    tell_of_giving_up(session, session->refusal == NULL ? refusal : session->refusal);
    if (note_as_open(session)) {
        release_layers(session, session->holder);
        if (session->application != 0) {
            release_layers(session, session->application);
        }
    }
    session->gave_up = 1;
}

static void give_front_door_up(launch_session *session, int ends) {
    char why[96];
    runtime_describe_ends(ends, why, sizeof why);
    const char *parts[4] = {"the ", language_of(front_of(session)), " layer ", why};
    cJSON *refusal = spisor_refusal_json(parts, 4, GIVEN_UP_FIX);
    give_up(session, refusal);
    cJSON_Delete(refusal);
}

void runtime_forget_as_open(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    if (session->application != 0) {
        runtime_forget_open_window(&place, session->application);
    }
    runtime_forget_open_window(&place, session->holder);
}

/** Holds again the layers another launch repaired after this one had given up. */
static void take_up_again(launch_session *session) {
    cJSON *refusal = NULL;
    int joined = runtime_join_layers(session, session->holder, &refusal) && join_for_application(session, &refusal);
    const cJSON *front = cJSON_GetObjectItemCaseSensitive(session->pids, runtime_layer_identity(front_of(session)));
    session->gave_up = !joined || front == NULL || front->valuedouble == 0;
    if (!session->gave_up) {
        runtime_forget_as_open(session);
    }
    cJSON_Delete(refusal);
}

static void keep_refusal(launch_session *session, cJSON *refusal) {
    if (refusal != NULL) {
        cJSON_Delete(session->refusal);
        session->refusal = refusal;
    }
}

/**
 * Reads the session's layers again, so one enabled or updated since the window opened starts as it is now; what this
 * launch knew stays when they cannot be read.
 */
static void renew_layers(launch_session *session) {
    cJSON *refusal = NULL;
    cJSON *layers = runtime_session_layers(session->place, session->loader_id, &refusal);
    if (cJSON_GetArraySize(layers) > 0) {
        cJSON_Delete(session->renewed);
        session->renewed = layers;
        session->layers = layers;
        layers = NULL;
    }
    cJSON_Delete(layers);
    cJSON_Delete(refusal);
}

/** Ends the front door when it is still starting, its time over. */
static void end_unready_front_door(const launch_session *session) {
    runtime_layer_look look;
    if (runtime_look_at_layer(session->place->state, runtime_layer_identity(front_of(session)), &look) &&
        look.life == LAYER_STARTING) {
        runtime_end_looked_at(&look);
    }
    runtime_end_look(&look);
}

/** Tells the user when the front door hands out something else than their application was started with. */
static void compare_published(launch_session *session, cJSON *published) {
    if (cJSON_Compare(published, session->published, 1)) {
        cJSON_Delete(published);
        return;
    }
    tell_about_layer(session, " was started again with other settings than this application was handed",
                     "close the application and start it again");
    cJSON_Delete(session->published);
    session->published = published;
}

/**
 * Tells a user who was told that the settings cannot be read that they are, so that a later time is told as another.
 */
static void tell_of_read_settings(const launch_session *session) {
    if (cJSON_GetObjectItemCaseSensitive(session->said, UNREAD_SETTINGS) != NULL) {
        const char *parts[3] = {"spisor: the settings are read again, and ", session->loader_id, " goes on with them"};
        runtime_tell(session, parts, 3);
        cJSON_DeleteItemFromObjectCaseSensitive(session->said, UNREAD_SETTINGS);
    }
}

/**
 * With the lock held, starts the front door again and whatever of the rest is due, lock then given up; 1 once whole.
 */
static int start_front_door(launch_session *session, spisor_lock *lock, cJSON **refusal) {
    double deadline = runtime_clock_milliseconds() + runtime_forming_milliseconds(session);
    session->waited_out = 0;
    int formed = runtime_join_layers(session, session->holder, refusal) &&
                 runtime_form_layers(session, deadline, refusal);
    spisor_unlock(lock);
    cJSON *published = formed ? runtime_await_session(session, 0, deadline, refusal) : NULL;
    int joined = published != NULL && join_for_application(session, refusal);
    if (published != NULL) {
        compare_published(session, published);
    }
    if (joined) {
        cJSON_Delete(session->refusal);
        session->refusal = NULL;
        tell_of_read_settings(session);
    } else if (!runtime_is_stopping(session) && session->waited_out) {
        end_unready_front_door(session);
    }
    return joined;
}

/**
 * Whether the layer last seen as look refused to start as the settings cannot be read, which the user is told once
 * until the front door is started again; -1 when memory runs out.
 */
static int waits_for_settings(const launch_session *session, const runtime_layer_look *look) {
    int out_of_memory = 0;
    if (runtime_json_text(look->record, "refused") == NULL) {
        return 0;
    }
    cJSON *unread = runtime_unready_settings(session->place->state, session->home, session->place->portable,
                                             &out_of_memory);
    int waits = unread != NULL;
    if (waits && cJSON_GetObjectItemCaseSensitive(session->said, UNREAD_SETTINGS) == NULL &&
        cJSON_AddTrueToObject(session->said, UNREAD_SETTINGS) != NULL) {
        const char *parts[2] = {" cannot start again yet: ", runtime_json_text(unread, "message")};
        char *what = spisor_joined_text(parts, 2);
        tell_about_layer(session, what == NULL ? parts[0] : what, runtime_json_text(unread, "fix"));
        spisor_memory_release(what);
    }
    cJSON_Delete(unread);
    return out_of_memory ? -1 : waits;
}

/**
 * Notes that the front door ended, unless another layer's end is why: 1 when it is due to be started, 0 when its pause
 * is not over, -1 once it ended too often, *ends then how often, or when memory runs out, *ends then 0. One that waits
 * for settings that can be read has not ended.
 */
static int is_front_door_due(const launch_session *session, cJSON *wire, const runtime_layer_look *look, int crashed,
                             int *ends) {
    const cJSON *front = front_of(session);
    const char *language = language_of(front);
    double now = runtime_clock_milliseconds();
    double due = runtime_repair_time(wire, language, "due");
    *ends = 0;
    int waits = isnan(due) && crashed ? waits_for_settings(session, look) : 0;
    if (waits != 0) {
        due = now + runtime_wait_of(RUNTIME_SETTINGS_PAUSE_MILLISECONDS);
        return waits > 0 && runtime_set_repair_time(wire, language, "due", due) ? 0 : -1;
    }
    if (isnan(due) && crashed) {
        *ends = runtime_note_end(session, wire, front, look);
        due = now + runtime_wait_of(runtime_repair_pause(*ends));
        if (*ends == 0 || *ends > RUNTIME_REPAIR_MOST_ENDS || !runtime_set_repair_time(wire, language, "due", due)) {
            return -1;
        }
    }
    return isnan(due) || now >= due;
}

/**
 * Notes what became of the other layers as they are installed now, and writes it, for the front door about to start; 0
 * as runtime_note_with_front.
 *
 * @implNote One this launch never knew may stand as left out, which another window noted that is closed by now.
 */
static int note_others(launch_session *session, cJSON *wire, cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    renew_layers(session);
    int noted = runtime_set_layer_back(wire, language_of(front_of(session)), 0);
    for (const cJSON *layer = front_of(session)->next; noted && layer != NULL; layer = layer->next) {
        noted = runtime_note_with_front(session, wire, layer, refusal);
    }
    return noted && runtime_write_session_wire(&place, wire, refusal);
}

/**
 * Starts the front door last seen as look again, crashed when it ended without a word, when that is due; takes lock.
 */
static void repair_front_door(launch_session *session, cJSON *wire, const runtime_layer_look *look, int crashed,
                              spisor_lock *lock) {
    runtime_session_place place = runtime_place_of_session(session);
    cJSON *refusal = NULL;
    int ends = 0;
    int another = !crashed ? 0 : runtime_refused_for_silence(look) ? 1 : runtime_has_new_end(session, wire);
    int due = another < 0 ? -1 : is_front_door_due(session, wire, look, crashed && !another, &ends);
    if (due == 1 && note_others(session, wire, &refusal)) {
        session->repairing = !start_front_door(session, lock, &refusal);
    } else {
        if (due == 0) {
            runtime_write_session_wire(&place, wire, &refusal);
        }
        spisor_unlock(lock);
    }
    if (ends > RUNTIME_REPAIR_MOST_ENDS) {
        give_front_door_up(session, ends);
    }
    keep_refusal(session, refusal);
}

/** Whether the look at a layer started again at endpoint, NULL for nowhere, found it ready there. */
static int is_ready_at(const runtime_layer_look *look, const char *endpoint) {
    const char *listens =
        runtime_json_text(cJSON_GetObjectItemCaseSensitive(look->record, "session"), "listens");
    return look->life == LAYER_READY &&
           (endpoint == NULL ? listens == NULL : listens != NULL && strcmp(listens, endpoint) == 0);
}

static int start_beside(launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                        cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    if (!runtime_set_repair_time(wire, language_of(layer), "started", runtime_clock_milliseconds()) ||
        !runtime_set_noted_run(wire, language_of(layer), 0) ||
        !runtime_write_session_wire(&place, wire, refusal)) {
        return 0;
    }
    cJSON *problem = NULL;
    int held = runtime_hold_layer(session, layer, runs(look) ? look->pid : 0, &problem);
    int noted = held || problem == NULL || runtime_note_unstartable(session, wire, layer, problem, refusal);
    cJSON_Delete(problem);
    return noted && join_for_application(session, refusal);
}

/**
 * Whether the front door is to be left alone for what it answers, the layer it would be replaced for ready since then.
 */
static int is_answering(launch_session *session, double ready) {
    runtime_layer_look look;
    int is_well = runtime_look_at_layer(session->place->state, runtime_layer_identity(front_of(session)), &look) &&
                  look.life == LAYER_READY;
    double pid = look.pid;
    runtime_end_look(&look);
    return is_well && runtime_clock_milliseconds() - ready < PAUSE_MILLISECONDS &&
           runtime_has_young_requests(pid, &session->connected, ready, ANSWER_MILLISECONDS);
}

static double front_door_run(const launch_session *session) {
    runtime_layer_look look;
    runtime_look_at_layer(session->place->state, runtime_layer_identity(front_of(session)), &look);
    double run = runtime_run_of(&look);
    runtime_end_look(&look);
    return run;
}

/** Lets a ready layer serve the session once it lasted long enough and no answer is cut for it, *joined then set. */
static int prove(launch_session *session, cJSON *wire, const cJSON *layer, int *joined) {
    const char *language = language_of(layer);
    double now = runtime_clock_milliseconds();
    double ready = runtime_repair_time(wire, language, "ready");
    if (isnan(ready)) {
        ready = now;
        if (!runtime_set_repair_time(wire, language, "ready", now)) {
            return 0;
        }
    }
    int ends = runtime_layer_ends(wire, language, runtime_now_milliseconds());
    double probation = runtime_wait_of(runtime_repair_probation(ends));
    *joined = now - ready >= probation && !is_answering(session, ready);
    return !*joined || (runtime_set_layer_back(wire, language, 1) &&
                        runtime_set_repair_time(wire, language, "replaces", front_door_run(session)));
}

static int trust_on(cJSON *wire, const char *language) {
    double now = runtime_clock_milliseconds();
    double until = runtime_repair_time(wire, language, "until");
    return (!isnan(until) && until - now > RUNTIME_REPAIR_TRUST_MILLISECONDS / 2) ||
           runtime_set_repair_time(wire, language, "until", now + RUNTIME_REPAIR_TRUST_MILLISECONDS);
}

/** Holds a layer that another window started, so that it stays when that one closes. */
static int hold_too(launch_session *session, const cJSON *layer, const runtime_layer_look *look, cJSON **refusal) {
    const cJSON *held = cJSON_GetObjectItemCaseSensitive(session->pids, runtime_layer_identity(layer));
    return !runs(look) || (cJSON_IsNumber(held) && held->valuedouble == look->pid) ||
           (runtime_join_layers(session, session->holder, refusal) && join_for_application(session, refusal));
}

/** Whether nothing comes of the start look found: it ended, is stuck by itself, or waits for one that is gone. */
static int is_over(const launch_session *session, const cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    return look->life != LAYER_STARTING || runtime_waits_in_vain(session, wire, layer, look) ||
           (runtime_is_stuck(session, look) && !runtime_waits_for_another(session, wire, layer, look));
}

/** Notes the end of the layer last seen as look, or that it waits for its settings; 0 as runtime_note_beside_front. */
static int note_beside(launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                       cJSON **refusal) {
    int waits = waits_for_settings(session, look);
    return waits == 0 ? runtime_note_beside_front(session, wire, layer, look, refusal)
                      : waits > 0 && runtime_await_settings(session, wire, layer, look, refusal);
}

/** Does what is due for a layer that is started again beside the session, *joined set once it belongs to it. */
static int go_on_repairing(launch_session *session, cJSON *wire, const cJSON *layer, int *joined, cJSON **refusal) {
    const char *language = language_of(layer);
    double now = runtime_clock_milliseconds();
    double started = runtime_repair_time(wire, language, "started");
    runtime_layer_look look;
    int done = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) &&
               trust_on(wire, language) &&
               hold_too(session, layer, &look, refusal);
    if (done && isnan(started)) {
        done = now < runtime_repair_time(wire, language, "due") || start_beside(session, wire, layer, &look, refusal);
    } else if (done && is_ready_at(&look, runtime_layer_endpoint(wire, language))) {
        done = now < runtime_repair_time(wire, language, "asked") || prove(session, wire, layer, joined);
    } else if (done && !runtime_is_to_leave_in_peace(session, &look) && is_over(session, wire, layer, &look)) {
        done = runtime_outlives_end(session, &look) || note_beside(session, wire, layer, &look, refusal);
    }
    runtime_end_look(&look);
    return done;
}

/** Repairs layer beside a front door that runs, *joined set when that has to be replaced to reach it. */
static int repair_beside(launch_session *session, cJSON *wire, const cJSON *layer, int settled, int *joined,
                         cJSON **refusal) {
    runtime_repair_state state = runtime_repair_of(wire, language_of(layer));
    runtime_layer_look look;
    if (state != RUNTIME_REPAIR_NONE) {
        return state == RUNTIME_REPAIR_AWAY || go_on_repairing(session, wire, layer, joined, refusal);
    }
    if (runtime_has_not_joined(session, wire, layer)) {
        return runtime_note_unjoined(session, wire, layer);
    }
    int done = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    int doubtful = runs(&look) || look.life == LAYER_SILENT;
    int leaves = done && runtime_is_to_leave_in_peace(session, &look);
    if (done && !leaves && !runtime_is_look_whole(&look, language_of(layer), wire) && (!doubtful || settled)) {
        done = (look.life == LAYER_SILENT && runtime_outlives_end(session, &look)) ||
               note_beside(session, wire, layer, &look, refusal);
    }
    runtime_end_look(&look);
    return done;
}

/** A front door still waiting for its layers has them started, as whoever formed the session may be gone. */
static int complete_session(launch_session *session, cJSON **refusal) {
    return runtime_join_layers(session, session->holder, refusal) &&
           runtime_form_layers(session, runtime_clock_milliseconds() + runtime_forming_milliseconds(session), refusal);
}

/** Repairs what is beside a front door that runs; 1 when that has to be replaced now to reach a layer that is back. */
static int repair_others(launch_session *session, cJSON *wire, int settled) {
    runtime_session_place place = runtime_place_of_session(session);
    cJSON *refusal = NULL;
    int done = 1;
    int replaces = 0;
    for (const cJSON *layer = front_of(session)->next; done && layer != NULL; layer = layer->next) {
        int joined = 0;
        done = repair_beside(session, wire, layer, settled, &joined, &refusal);
        replaces = replaces || (joined && runtime_layer_endpoint(wire, language_of(layer)) != NULL);
    }
    done = done && runtime_write_session_wire(&place, wire, &refusal);
    keep_refusal(session, refusal);
    return done && replaces;
}

/** Has a front door that runs give way to one that is connected to what the session has now; takes lock. */
static void replace_front_door(launch_session *session, cJSON *wire, const runtime_layer_look *look, spisor_lock *lock) {
    session->outdated = look->pid;
    repair_front_door(session, wire, look, 0, lock);
    session->outdated = 0;
}

/** Has the session go on without every layer that is late by now and was not noted so; 0 when memory runs out. */
static int note_late_layers(const launch_session *session, cJSON *wire) {
    runtime_session_place place = runtime_place_of_session(session);
    int noted = 1;
    int late = 0;
    for (const cJSON *layer = front_of(session)->next; noted && layer != NULL; layer = layer->next) {
        runtime_layer_look look;
        noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        if (noted && runtime_repair_of(wire, language_of(layer)) == RUNTIME_REPAIR_NONE &&
            runtime_is_late(session, &look)) {
            noted = runtime_note_late(session, wire, layer, &look);
            late = 1;
        }
        runtime_end_look(&look);
    }
    cJSON *refusal = NULL;
    int written = !late || (noted && runtime_write_session_wire(&place, wire, &refusal));
    cJSON_Delete(refusal);
    return noted && written;
}

/** Does with the lock held what is due, giving it up. */
static void repair_session(launch_session *session, cJSON *wire, int settled, spisor_lock *lock) {
    const cJSON *front = front_of(session);
    runtime_layer_look look;
    int looked = note_late_layers(session, wire);
    looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(front), &look) && looked;
    int whole = looked && runtime_is_look_whole(&look, language_of(front), wire);
    int crashed = look.life == LAYER_ENDED || look.life == LAYER_SILENT;
    if (!looked || (!whole && (runs(&look) || look.life == LAYER_SILENT) && !settled)) {
        spisor_unlock(lock);
    } else if (!whole) {
        if (look.life == LAYER_SILENT && !runtime_is_to_leave_in_peace(session, &look)) {
            runtime_end_looked_at(&look);
        }
        repair_front_door(session, wire, &look, crashed, lock);
    } else if (runtime_starts_in_vain(session, wire, &look) == 1) {
        replace_front_door(session, wire, &look, lock);
    } else if (look.life == LAYER_STARTING) {
        cJSON *refusal = NULL;
        complete_session(session, &refusal);
        spisor_unlock(lock);
        keep_refusal(session, refusal);
    } else if (repair_others(session, wire, settled)) {
        replace_front_door(session, wire, &look, lock);
    } else {
        spisor_unlock(lock);
    }
    runtime_end_look(&look);
}

/** The session's wire record, or a new one a repair notes its first end in; NULL when memory runs out. */
static cJSON *wire_of(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    cJSON *refusal = NULL;
    int out_of_memory = 0;
    cJSON *wire = runtime_session_wire(&place, &out_of_memory);
    wire = wire != NULL || out_of_memory ? wire : runtime_new_session_wire(&refusal);
    cJSON_Delete(refusal);
    return wire;
}

/** Whether a newer version runs the session by now, whose windows see to it; 1 when memory runs out. */
static int is_run_by_newer(const launch_session *session) {
    cJSON *refusal = NULL;
    int is_newer = runtime_is_newer_session_running(session->place->state, session->loader_id, &refusal);
    cJSON_Delete(refusal);
    return is_newer != 0;
}

static void repair_locked(launch_session *session, int settled) {
    cJSON *refusal = NULL;
    spisor_lock *lock = runtime_lock_session(session, runtime_clock_milliseconds() + LOCK_MILLISECONDS, &refusal);
    cJSON *wire = lock == NULL || is_run_by_newer(session) ? NULL : wire_of(session);
    if (wire != NULL) {
        repair_session(session, wire, settled, lock);
    } else {
        spisor_unlock(lock);
    }
    cJSON_Delete(wire);
    cJSON_Delete(refusal);
}

/** Writes which layers serve the front door again, wire as it was read without the lock telling whether to. */
static void forget_silences(launch_session *session, cJSON *wire) {
    runtime_session_place place = runtime_place_of_session(session);
    cJSON *refusal = NULL;
    if (!runtime_forget_silences(session, wire)) {
        return;
    }
    spisor_lock *lock = runtime_lock_session(session, runtime_clock_milliseconds() + LOCK_MILLISECONDS, &refusal);
    cJSON *now = lock == NULL ? NULL : wire_of(session);
    if (now != NULL && runtime_forget_silences(session, now)) {
        runtime_write_session_wire(&place, now, &refusal);
    }
    cJSON_Delete(now);
    spisor_unlock(lock);
    cJSON_Delete(refusal);
}

static void say_what_changed(launch_session *session) {
    cJSON *wire = wire_of(session);
    runtime_say_what_is_away(session, wire);
    runtime_say_what_is_back(session, wire);
    cJSON_Delete(wire);
}

/** Holds, for this launch and its application, what neither could hold before; tried again with the next look. */
static void hold_what_is_unheld(launch_session *session) {
    cJSON *refusal = NULL;
    session->is_unheld = 0;
    int held = runtime_join_layers(session, session->holder, &refusal) && join_for_application(session, &refusal);
    cJSON_Delete(refusal);
    session->is_unheld = session->is_unheld || !held;
    while (!session->is_unheld && session->unheld->child != NULL) {
        cJSON_Delete(cJSON_DetachItemViaPointer(session->unheld, session->unheld->child));
    }
}

static void hold_on(const launch_session *session, const char *identity) {
    const char *state = session->place->state;
    double pid = 0;
    int out_of_memory = 0;
    cJSON *refusal = NULL;
    if (!runtime_is_held_by(state, identity, session->application)) {
        runtime_processes_join(state, identity, session->application, &pid, &out_of_memory, &refusal);
    }
    cJSON_Delete(refusal);
}

/** Holds again for the application what another keeper of it let go of as that one closed. */
static void hold_on_for_application(const launch_session *session) {
    const cJSON *each;
    cJSON_ArrayForEach(each, session->layers) {
        hold_on(session, runtime_layer_identity(each));
    }
}

void runtime_watch_session(launch_session *session) {
    session_state found = {0, 0};
    if (!session->watched || is_run_by_newer(session)) {
        return;
    }
    cJSON *wire = wire_of(session);
    int judged = wire != NULL && judge_session(session, wire, &found);
    if (judged) {
        forget_silences(session, wire);
    }
    cJSON_Delete(wire);
    if (!judged) {
        return;
    }
    int settled = is_doubt_settled(session, found.doubtful);
    session->repairing = found.broken || found.doubtful;
    if (session->gave_up && !session->repairing) {
        take_up_again(session);
    } else if (!session->gave_up && (found.broken || settled)) {
        repair_locked(session, settled);
    }
    session->repairing = session->repairing && !session->gave_up;
    if (session->is_unheld && !session->repairing && !session->gave_up) {
        hold_what_is_unheld(session);
    }
    if (runtime_is_application_running(session) && !session->gave_up) {
        hold_on_for_application(session);
    }
    say_what_changed(session);
}
