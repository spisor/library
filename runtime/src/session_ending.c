#include "session_ending.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "refusal_json.h"
#include "file_times.h"
#include "json_members.h"
#include "open_requests.h"
#include "ready_timeout.h"
#include "session_endpoint.h"
#include "session_hanging.h"
#include "session_joining.h"
#include "session_repairs.h"

#define UNREACHED "could not be reached"
#define UNJOINED "is ready, but the front door could not be started again to reach it"
#define JOINING_PAUSE_MILLISECONDS 20000.0
#define MINUTE_MILLISECONDS 60000.0

static const char *language_of(const cJSON *layer) {
    return runtime_json_text(layer, "language");
}

static const char *session_endpoint(const cJSON *wire, const char *language) {
    return runtime_json_text(cJSON_GetObjectItemCaseSensitive(wire, "endpoints"), language);
}

void runtime_describe_ends(int ends, char *text, size_t capacity) {
    if (ends < 2) {
        snprintf(text, capacity, "ended");
    } else {
        snprintf(text, capacity, "ended %d times within %g minutes", ends,
                 RUNTIME_REPAIR_SPAN_MILLISECONDS / MINUTE_MILLISECONDS);
    }
}

/** runtime_describe_ends of layer's ends, the last of which look saw, told apart when it was stuck. */
static void describe_last_end(const launch_session *session, const runtime_layer_look *look, int ends, char *text,
                              size_t capacity) {
    runtime_describe_ends(ends, text, capacity);
    if (look->life == LAYER_READY && ends < 2) {
        snprintf(text, capacity, UNREACHED);
    }
    if (runtime_is_stuck(session, look)) {
        char lateness[64];
        size_t used = ends < 2 ? 0 : strlen(text);
        runtime_describe_lateness(1, lateness, sizeof lateness);
        snprintf(text + used, capacity - used, "%s%s", ends < 2 ? "" : ", and now ", lateness);
    }
}

/** Whether the run that ended had been ready for so long that it says nothing of the ends before it. */
static int ran_well(const runtime_layer_look *look) {
    double published = runtime_number_or_nan(look->record, "publishedAt");
    int served = look->record != NULL && runtime_json_text(look->record, "refused") == NULL &&
                 !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(look->record, "planned"));
    return served && !isnan(published) && runtime_now_milliseconds() - published >= RUNTIME_REPAIR_WELL_MILLISECONDS;
}

int runtime_is_end_new(const cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    return look->life == LAYER_ENDED && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(look->record, "waits")) &&
           runtime_noted_run(wire, language_of(layer)) != runtime_run_of(look);
}

static int names(const cJSON *endpoints, const char *endpoint) {
    const cJSON *each;
    cJSON_ArrayForEach(each, endpoints) {
        if (endpoint != NULL && cJSON_IsString(each) && strcmp(each->valuestring, endpoint) == 0) {
            return 1;
        }
    }
    return 0;
}

/** What became of the layers that one imports from: each it named stands, some still start, or some is gone. */
typedef enum import_state { IMPORTS_STAND, IMPORTS_START, IMPORTS_GONE } import_state;

/**
 * Whether other runs where the session had it as layers connected to it; taken to stand when memory runs out. For one
 * that can do without it, not required, it is gone once it is overdue in a session that goes on without it.
 */
static import_state state_of_import(const launch_session *session, const cJSON *wire, const cJSON *other,
                                    int is_required) {
    const char *endpoint = session_endpoint(wire, language_of(other));
    const char *now = runtime_layer_endpoint(wire, language_of(other));
    runtime_layer_look look;
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(other), &look);
    int runs = look.life != LAYER_NONE && look.life != LAYER_ENDED && endpoint != NULL && now != NULL &&
               strcmp(endpoint, now) == 0;
    int is_given_up = !is_required && runtime_is_overdue(session, &look) &&
                      runtime_repair_of(wire, language_of(other)) != RUNTIME_REPAIR_NONE;
    import_state state = !looked                       ? IMPORTS_STAND
                         : !runs || is_given_up        ? IMPORTS_GONE
                         : look.life == LAYER_STARTING ? IMPORTS_START
                                                       : IMPORTS_STAND;
    runtime_end_look(&look);
    return state;
}

static import_state state_of_imports(const launch_session *session, const cJSON *wire, const cJSON *layer,
                                     const runtime_layer_look *look) {
    const cJSON *connected = cJSON_GetObjectItemCaseSensitive(look->record, "session");
    const cJSON *imports = cJSON_GetObjectItemCaseSensitive(connected, "imports");
    const cJSON *required = cJSON_GetObjectItemCaseSensitive(connected, "required");
    import_state worst = IMPORTS_STAND;
    for (const cJSON *other = session->layers->child->next; other != NULL; other = other->next) {
        const char *endpoint = session_endpoint(wire, language_of(other));
        if (other != layer && names(imports, endpoint)) {
            import_state state = state_of_import(session, wire, other, names(required, endpoint));
            worst = state > worst ? state : worst;
        }
    }
    return worst;
}

int runtime_waits_in_vain(const launch_session *session, const cJSON *wire, const cJSON *layer,
                          const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && state_of_imports(session, wire, layer, look) == IMPORTS_GONE;
}

int runtime_waits_for_another(const launch_session *session, const cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look) {
    return look->life == LAYER_STARTING && state_of_imports(session, wire, layer, look) == IMPORTS_START;
}

/** Whether layer refused to serve, or is ended while it starts, as one it imports from is gone: no end of its own. */
static int follows_another_end(const launch_session *session, const cJSON *wire, const cJSON *layer,
                               const runtime_layer_look *look) {
    return (look->life == LAYER_STARTING || runtime_json_text(look->record, "refused") != NULL) &&
           state_of_imports(session, wire, layer, look) == IMPORTS_GONE;
}

static int names_run(const cJSON *session, const char *name, const cJSON *layer, const runtime_layer_look *look) {
    return runtime_number_or_nan(cJSON_GetObjectItemCaseSensitive(session, name), language_of(layer)) == look->started;
}

int runtime_refused_for_silence(const runtime_layer_look *look) {
    const cJSON *session = cJSON_GetObjectItemCaseSensitive(look->record, "session");
    return runtime_json_text(look->record, "refused") != NULL &&
           (cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(session, "unreached")) > 0 ||
            cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(session, "unasked")) > 0);
}

layer_silence runtime_silence_of(const launch_session *session, const cJSON *layer, const runtime_layer_look *look) {
    runtime_layer_look front;
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &front);
    int got_ready = looked && (look->life == LAYER_READY || look->life == LAYER_SILENT);
    int refused = got_ready && runtime_json_text(front.record, "refused") != NULL;
    const cJSON *told = refused ? cJSON_GetObjectItemCaseSensitive(front.record, "session") : NULL;
    layer_silence silence = names_run(told, "unreached", layer, look) ? LAYER_UNREACHED
                            : names_run(told, "unasked", layer, look) ? LAYER_UNASKED
                                                                      : LAYER_ANSWERED;
    runtime_end_look(&front);
    return silence;
}

int runtime_forget_silences(const launch_session *session, cJSON *wire) {
    const cJSON *front = session->layers->child;
    runtime_layer_look look;
    int forgotten = 0;
    int serves = runtime_look_at_layer(session->place->state, runtime_layer_identity(front), &look) &&
                 look.life == LAYER_READY;
    const cJSON *imports =
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(look.record, "session"), "imports");
    for (const cJSON *layer = front->next; serves && layer != NULL; layer = layer->next) {
        const char *language = language_of(layer);
        if (runtime_repair_of(wire, language) == RUNTIME_REPAIR_NONE && names(imports, session_endpoint(wire, language)) &&
            !runtime_is_unreached_by(&look, language)) {
            forgotten = runtime_forget_layer_missed(wire, language) || forgotten;
        }
    }
    runtime_end_look(&look);
    return forgotten;
}

int runtime_note_end(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    const char *language = language_of(layer);
    const char *build = runtime_json_text(cJSON_GetObjectItemCaseSensitive(look->record, "session"), "build");
    int other = runtime_is_other_build(wire, language, build);
    if (other < 0 || !runtime_set_noted_run(wire, language, runtime_run_of(look))) {
        return 0;
    }
    if (other || ran_well(look)) {
        runtime_forget_layer_ends(wire, language);
    }
    double now = runtime_now_milliseconds();
    int before = runtime_layer_ends(wire, language, now);
    return !follows_another_end(session, wire, layer, look) ? runtime_note_layer_end(wire, language, now)
           : before > 0                                     ? before
                                                            : 1;
}

/** Keeps why language's layer is not there, with what its run said of it; 0 when memory runs out. */
static int keep_why(cJSON *wire, const char *language, const runtime_layer_look *look, const char *why) {
    const char *refused = runtime_json_text(look->record, "refused");
    const char *parts[3] = {why, refused == NULL ? "" : ", since ", refused == NULL ? "" : refused};
    char *whole = spisor_joined_text(parts, 3);
    int kept = whole != NULL && runtime_set_layer_why(wire, language, whole);
    spisor_memory_release(whole);
    return kept;
}

static int set_away(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                    runtime_absence_cause cause, const char *why) {
    char *text = runtime_absence_text(session, ABSENT_FOR_GOOD, language_of(layer), look->record, why);
    int set = text != NULL && runtime_set_layer_away(wire, language_of(layer), cause, text) &&
              keep_why(wire, language_of(layer), look, why);
    spisor_memory_release(text);
    return set;
}

/** Has layer started again once milliseconds are over, at an endpoint of its own when it had one. */
static int start_again_after_milliseconds(const launch_session *session, cJSON *wire, const cJSON *layer,
                                          const runtime_layer_look *look, double milliseconds, const char *why,
                                          cJSON **refusal) {
    runtime_session_place place = runtime_place_of_session(session);
    int listens = runtime_layer_endpoint(wire, language_of(layer)) != NULL;
    char *endpoint = listens ? runtime_name_endpoint(&place, refusal) : NULL;
    char *text = runtime_absence_text(session, ABSENT_FOR_NOW, language_of(layer), look->record, why);
    int set = (!listens || endpoint != NULL) && text != NULL &&
              runtime_set_layer_again(wire, language_of(layer), endpoint, text,
                                      runtime_clock_milliseconds() + runtime_wait_of(milliseconds)) &&
              keep_why(wire, language_of(layer), look, why);
    spisor_memory_release(text);
    spisor_memory_release(endpoint);
    return set;
}

/** The same once the pause is over that so many ends of layer call for. */
static int start_again(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                       int ends, const char *why, cJSON **refusal) {
    return start_again_after_milliseconds(session, wire, layer, look, runtime_repair_pause(ends), why, refusal);
}

/**
 * Removes what the ended run of layer left where the session has it listen.
 *
 * @implNote The record goes on naming that endpoint, as those that imported from it do, so nobody else would.
 */
static void remove_socket(const cJSON *wire, const cJSON *layer) {
    const char *endpoint = session_endpoint(wire, language_of(layer));
    if (endpoint != NULL) {
        runtime_remove_endpoint(endpoint);
    }
}

int runtime_note_beside_front(launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                           cJSON **refusal) {
    int ends = runtime_note_end(session, wire, layer, look);
    if (ends == 0) {
        return 0;
    }
    char why[128];
    describe_last_end(session, look, ends, why, sizeof why);
    remove_socket(wire, layer);
    if (ends > RUNTIME_REPAIR_MOST_ENDS) {
        runtime_end_looked_at(look);
        return set_away(session, wire, layer, look, RUNTIME_ABSENT_GIVEN_UP, why);
    }
    return start_again(session, wire, layer, look, ends, why, refusal);
}

int runtime_await_settings(const launch_session *session, cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look,
                        cJSON **refusal) {
    remove_socket(wire, layer);
    return runtime_set_noted_run(wire, language_of(layer), runtime_run_of(look)) &&
           start_again_after_milliseconds(session, wire, layer, look, RUNTIME_SETTINGS_PAUSE_MILLISECONDS,
                                          "waits for its settings", refusal);
}

/** Lets a layer whose end was noted before join a new front door, unless it was given up or is still on trial. */
static int let_back(cJSON *wire, const cJSON *layer, runtime_repair_state state) {
    int ends = runtime_layer_ends(wire, language_of(layer), runtime_now_milliseconds());
    return state == RUNTIME_REPAIR_AGAIN || ends > RUNTIME_REPAIR_MOST_ENDS ||
           runtime_set_layer_back(wire, language_of(layer), 0);
}

static int go_on_without(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                         cJSON **refusal);

int runtime_note_with_front(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    runtime_repair_state state = runtime_repair_of(wire, language_of(layer));
    runtime_layer_look look;
    int noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    if (noted && state != RUNTIME_REPAIR_NONE) {
        noted = runtime_is_late(session, &look) || let_back(wire, layer, state);
    } else if (noted && runtime_silence_of(session, layer, &look) != LAYER_ANSWERED) {
        noted = go_on_without(session, wire, layer, &look, refusal);
    } else if (noted && runtime_is_end_new(wire, layer, &look)) {
        int ends = runtime_note_end(session, wire, layer, &look);
        char why[128];
        describe_last_end(session, &look, ends, why, sizeof why);
        remove_socket(wire, layer);
        noted = ends > RUNTIME_REPAIR_MOST_ENDS ? set_away(session, wire, layer, &look, RUNTIME_ABSENT_GIVEN_UP, why)
                : ends > 1                      ? start_again(session, wire, layer, &look, ends, why, refusal)
                                                : ends == 1;
    }
    runtime_end_look(&look);
    return noted;
}

/** Whether the front door is to be left alone for what it may be answering; -1 when memory runs out. */
static int is_front_door_answering(const launch_session *session) {
    runtime_layer_look look;
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &look);
    int answers = !looked ? -1 : look.life == LAYER_READY ? runtime_has_open_requests(look.pid) : 0;
    runtime_end_look(&look);
    return answers;
}

int runtime_note_at_launch(launch_session *session, cJSON *wire, const cJSON *layer, cJSON **refusal) {
    const char *language = language_of(layer);
    const char *endpoint = session_endpoint(wire, language);
    runtime_layer_look look;
    if (endpoint == NULL || runtime_repair_of(wire, language) != RUNTIME_REPAIR_NONE) {
        return 1;
    }
    int noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    int runs = look.life == LAYER_READY || look.life == LAYER_STARTING;
    if (noted && (look.life == LAYER_ENDED ? runtime_is_end_new(wire, layer, &look) : !runs)) {
        int is_first = ran_well(&look) || runtime_layer_ends(wire, language, runtime_now_milliseconds()) == 0;
        int answers = is_first ? is_front_door_answering(session) : 1;
        noted = answers == 0 ? runtime_note_end(session, wire, layer, &look)
                             : answers > 0 && runtime_note_beside_front(session, wire, layer, &look, refusal);
    }
    runtime_end_look(&look);
    return noted;
}

int runtime_has_run_failed(const launch_session *session, const cJSON *wire, const cJSON *layer,
                           const runtime_layer_look *look) {
    const char *endpoint = session_endpoint(wire, language_of(layer));
    const char *listens = runtime_json_text(cJSON_GetObjectItemCaseSensitive(look->record, "session"), "listens");
    int is_of_session = endpoint != NULL && listens != NULL && strcmp(endpoint, listens) == 0;
    runtime_session_layer read = {.pid = look->pid, .record = look->record};
    int is_lost = look->life == LAYER_NONE
                      ? cJSON_GetObjectItemCaseSensitive(session->started, runtime_layer_identity(layer)) != NULL
                      : runtime_is_late(session, look) || runtime_silence_of(session, layer, look) != LAYER_ANSWERED ||
                            (look->life == LAYER_READY && is_of_session && !runtime_is_layer_listening(&read));
    return runtime_is_end_new(wire, layer, look) ||
           (is_lost && runtime_repair_of(wire, language_of(layer)) == RUNTIME_REPAIR_NONE);
}

/**
 * Has the session go on without a layer that runs where it listens, until asked, a time of runtime_clock_milliseconds.
 */
static int leave_running(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                         const char *why, double asked) {
    const char *language = language_of(layer);
    double now = runtime_clock_milliseconds();
    char *text = runtime_absence_text(session, ABSENT_FOR_NOW, language, look->record, why);
    int left = text != NULL && runtime_set_layer_again(wire, language, session_endpoint(wire, language), text, now) &&
               keep_why(wire, language, look, why) &&
               runtime_set_repair_time(wire, language, "started", now) &&
               runtime_set_repair_time(wire, language, "asked", asked);
    spisor_memory_release(text);
    return left;
}

int runtime_note_late(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look) {
    char why[64];
    runtime_describe_lateness(0, why, sizeof why);
    return leave_running(session, wire, layer, look, why, runtime_clock_milliseconds());
}

/** Has the session go on without a layer the front door got no answer of, which is not to be ended for that yet. */
static int go_on_without_silent(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                                int missed) {
    double asked = runtime_clock_milliseconds() + runtime_wait_of(runtime_repair_pause(missed + 1));
    return missed > RUNTIME_REPAIR_MOST_ENDS ? set_away(session, wire, layer, look, RUNTIME_ABSENT_GIVEN_UP, UNREACHED)
                                             : leave_running(session, wire, layer, look, UNREACHED, asked);
}

/** @implNote Counted as what the front door lacked, since it says nothing of the layer, which is never ended for it. */
int runtime_note_unjoined(const launch_session *session, cJSON *wire, const cJSON *layer) {
    const char *language = language_of(layer);
    runtime_layer_look front;
    runtime_look_at_layer(session->place->state, runtime_layer_identity(session->layers->child), &front);
    const char *why = runtime_is_unreached_by(&front, language) ? UNREACHED : UNJOINED;
    double run = runtime_run_of(&front);
    runtime_end_look(&front);
    runtime_layer_look look;
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
    int failed = looked ? runtime_note_layer_missed(wire, language, runtime_run_of(&look), 0,
                                                    runtime_now_milliseconds()) : 0;
    double asked = runtime_clock_milliseconds() + runtime_wait_of(JOINING_PAUSE_MILLISECONDS);
    int noted = failed > RUNTIME_REPAIR_MOST_ENDS
                    ? set_away(session, wire, layer, &look, RUNTIME_ABSENT_GIVEN_UP, why)
                    : failed > 0 && leave_running(session, wire, layer, &look, why, asked) &&
                          runtime_set_repair_time(wire, language, "replaces", run);
    runtime_end_look(&look);
    return noted;
}

/** Has the session go on without layer, whose run failed at a launch; 0 as start_again. */
static int go_on_without(const launch_session *session, cJSON *wire, const cJSON *layer, const runtime_layer_look *look,
                         cJSON **refusal) {
    if (runtime_is_late(session, look)) {
        return runtime_note_late(session, wire, layer, look);
    }
    layer_silence silence = runtime_silence_of(session, layer, look);
    int missed = silence == LAYER_ANSWERED ? 0
                                           : runtime_note_layer_missed(wire, language_of(layer), runtime_run_of(look),
                                                                       silence == LAYER_UNREACHED,
                                                                       runtime_now_milliseconds());
    if (silence != LAYER_ANSWERED && (missed < 2 || silence == LAYER_UNASKED)) {
        return missed > 0 && go_on_without_silent(session, wire, layer, look, missed);
    }
    int ends = runtime_note_end(session, wire, layer, look);
    char why[128];
    describe_last_end(session, look, ends, why, sizeof why);
    runtime_end_looked_at(look);
    remove_socket(wire, layer);
    return ends == 0                         ? 0
           : ends > RUNTIME_REPAIR_MOST_ENDS ? set_away(session, wire, layer, look, RUNTIME_ABSENT_GIVEN_UP, why)
                                             : start_again(session, wire, layer, look, ends, why, refusal);
}

int runtime_note_failed_launch(launch_session *session, cJSON *wire, cJSON **refusal) {
    int noted = 1;
    for (const cJSON *layer = session->layers->child->next; noted && layer != NULL; layer = layer->next) {
        runtime_layer_look look;
        noted = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look);
        if (noted && runtime_has_run_failed(session, wire, layer, &look)) {
            noted = go_on_without(session, wire, layer, &look, refusal);
        }
        runtime_end_look(&look);
    }
    return noted;
}

int runtime_note_unstartable(launch_session *session, cJSON *wire, const cJSON *layer, const cJSON *problem,
                          cJSON **refusal) {
    const char *language = language_of(layer);
    const char *parts[4] = {"did not start: ", runtime_json_text(problem, "message"), "; ",
                            runtime_json_text(problem, "fix")};
    runtime_layer_look look;
    char *why = spisor_joined_text(parts, 4);
    int looked = runtime_look_at_layer(session->place->state, runtime_layer_identity(layer), &look) && why != NULL;
    int ends = looked && runtime_set_noted_run(wire, language, runtime_run_of(&look))
                   ? runtime_note_layer_end(wire, language, runtime_now_milliseconds())
                   : 0;
    int noted = ends > 0 && (ends <= RUNTIME_REPAIR_MOST_ENDS
                                 ? start_again(session, wire, layer, &look, ends, why, refusal)
                                 : set_away(session, wire, layer, &look, RUNTIME_ABSENT_COULD_NOT_START, why));
    runtime_end_look(&look);
    spisor_memory_release(why);
    return noted;
}
