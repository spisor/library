#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_look.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "refusal_json.h"
#include "file_times.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "ready_timeout.h"
#include "session_joining.h"
#include "session_repairs.h"
#include "session_open.h"
#include "session_windows.h"
#include "visible_text.h"

#define ENDING_MILLISECONDS 2000
#define POLL_MILLISECONDS 10
#define OUT_OF_MEMORY "spisor ran out of memory"

/** Long enough that one which joins at once is not told to wait. */
#define HELD_BACK_MILLISECONDS 1000
#define JOINS_LATER "joins at the next pause of some seconds between requests, as it would cut a running one"
#define TRIED_AGAIN "tried again"
/** What `said` keeps besides languages; no language has a space. */
#define UNREAD_WINDOWS "unread windows"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

const char *runtime_layer_identity(const cJSON *layer) {
    return runtime_json_text(layer, "hostId");
}

runtime_session_place runtime_place_of_session(const launch_session *session) {
    runtime_session_place place = {session->place->state, session->loader_id,
                                   runtime_json_text(cJSON_GetArrayItem(session->layers, 0), "language"),
                                   session->place->environment};
    return place;
}

double runtime_process_of(const runtime_layer_look *look) {
    return look->record == NULL ? look->pid : runtime_number_or_nan(look->record, "pid");
}

int runtime_end_looked_at(const runtime_layer_look *look) {
    if (look->life == LAYER_NEWER) {
        return 0;
    }
    double pid = runtime_process_of(look);
    if (runtime_end_process(pid, look->started)) {
        double until = runtime_clock_milliseconds() + ENDING_MILLISECONDS;
        while (runtime_is_process(pid, look->started) && runtime_clock_milliseconds() < until) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return look->started > 0 && !runtime_is_process(pid, look->started);
}

int runtime_is_session_held_by_others(const launch_session *session) {
    const cJSON *layer;
    int held = 0;
    cJSON_ArrayForEach(layer, session->layers) {
        int others = runtime_is_held_by_others(session->place->state, runtime_layer_identity(layer), session->holder);
        if (others < 0) {
            return -1;
        }
        held = held || others;
    }
    return held;
}

static void tell_of_unread_windows(const launch_session *session, const runtime_session_place *place) {
    char *folder = runtime_session_windows_folder(place);
    const char *parts[5] = {"spisor: which windows of ", session->loader_id, " are open cannot be read at ",
                            folder == NULL ? "its notes" : folder, ", so its session goes on as if one was"};
    const char *way_out[4] = {"close every window of ", session->loader_id, ", then remove ",
                              folder == NULL ? "them" : folder};
    if (cJSON_GetObjectItemCaseSensitive(session->said, UNREAD_WINDOWS) == NULL &&
        cJSON_AddTrueToObject(session->said, UNREAD_WINDOWS) != NULL) {
        char *fix = spisor_joined_text(way_out, 4);
        runtime_tell_with_fix(session, parts, 5, fix);
        spisor_memory_release(fix);
    }
    spisor_memory_release(folder);
}

int runtime_is_open_elsewhere(const launch_session *session) {
    runtime_session_place place = runtime_place_of_session(session);
    runtime_session_openness openness = runtime_look_for_windows(&place, session->holder);
    if (openness == RUNTIME_SESSION_UNREAD) {
        tell_of_unread_windows(session, &place);
    }
    return openness == RUNTIME_SESSION_OPENNESS_OUT_OF_MEMORY ? -1 : openness != RUNTIME_SESSION_CLOSED;
}

/** The plugins the layer of language runs, as its last run recorded them, else as the loader's settings choose them. */
static const cJSON *plugins_of(const launch_session *session, const char *language, const cJSON *record) {
    const cJSON *ran = member(member(member(record, "session"), "run"), "plugins");
    const cJSON *layer;
    if (cJSON_GetArraySize(ran) > 0) {
        return ran;
    }
    cJSON_ArrayForEach(layer, session->layers) {
        if (strcmp(runtime_json_text(layer, "language"), language) == 0) {
            return member(layer, "plugins");
        }
    }
    return NULL;
}

/** The names of plugins' members joined, freed; the text without for none, NULL when memory runs out. */
static char *joined_names(const cJSON *plugins, const char *without) {
    char *joined = spisor_joined_text(&without, 1);
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        const char *parts[3] = {joined, ", ", plugin->string};
        int first = plugin == plugins->child;
        char *longer = joined == NULL ? NULL : spisor_joined_text(first ? parts + 2 : parts, first ? 1 : 3);
        spisor_memory_release(joined);
        joined = longer;
    }
    return joined;
}

char *runtime_absence_text(const launch_session *session, layer_absence absence, const char *language,
                           const cJSON *record,
                        const char *why) {
    const char *refused = runtime_json_text(record, "refused");
    char *names = joined_names(plugins_of(session, language, record), "some of its plugins");
    int stays = absence == ABSENT_FOR_GOOD;
    const char *parts[10] = {stays ? "until every window of " : "", session->loader_id,
                             stays ? " is closed, its session goes on without " : " goes on for now without ",
                             names, ": the ", language, " layer ", why, refused == NULL ? "" : ", since ",
                             refused == NULL ? "" : refused};
    char *text = names == NULL ? NULL : spisor_joined_text(parts, 10);
    spisor_memory_release(names);
    return text;
}

void runtime_tell_of_leaving(const launch_session *session, const cJSON *layer, const cJSON *record,
                             const char *way_out) {
    char *names = joined_names(plugins_of(session, runtime_json_text(layer, "language"), record), "a plugin");
    const char *parts[7] = {"spisor: waiting for ", names == NULL ? "a plugin" : names, " of ", session->loader_id,
                            " to end, up to 10 seconds, as it may be saving something", "; Ctrl+C ", way_out};
    runtime_tell_for_now(session, parts, session->is_kept ? 5 : 7);
    spisor_memory_release(names);
}

static int is_told(const launch_session *session, const char *language, const char *text) {
    const char *said = runtime_json_text(session->said, language);
    return said != NULL && strcmp(said, text) == 0;
}

/**
 * parts joined, every fix in them as the user can run it and with nothing a terminal acts on; freed, NULL out of
 * memory.
 */
static char *shown_text(const launch_session *session, const char *const *parts, size_t count) {
    char *text = spisor_joined_text(parts, count);
    char *named = text == NULL ? NULL : runtime_runnable_text(session->place, text);
    char *shown = named == NULL ? NULL : spisor_visible_text(named);
    spisor_memory_release(named);
    spisor_memory_release(text);
    return shown;
}

static void say_shown(const launch_session *session, const char *shown, const char *fix, int is_passing) {
    if (session->caller != NULL) {
        session->caller->say(session->caller->context, shown, fix, is_passing);
    }
}

void runtime_tell_for_now(const launch_session *session, const char *const *parts, size_t count) {
    char *shown = shown_text(session, parts, count);
    say_shown(session, shown == NULL ? OUT_OF_MEMORY : shown, NULL, 1);
    spisor_memory_release(shown);
}

/** The entry as a launch note holds it, each of its lines with its end; NULL when memory runs out. */
static cJSON *noted_entry(const char *line, const char *fix) {
    const char *parts[5] = {line, "\n", "fix: ", fix, "\n"};
    char *text = spisor_joined_text(parts, fix == NULL ? 2 : 5);
    cJSON *entry = text == NULL ? NULL : cJSON_CreateString(text);
    spisor_memory_release(text);
    return entry;
}

static cJSON *told_entry(const char *line, const char *fix) {
    cJSON *entry = cJSON_CreateObject();
    if (entry != NULL && (cJSON_AddStringToObject(entry, "line", line) == NULL ||
                          (fix != NULL && cJSON_AddStringToObject(entry, "fix", fix) == NULL))) {
        cJSON_Delete(entry);
        entry = NULL;
    }
    return entry;
}

void runtime_tell_with_fix(const launch_session *session, const char *const *parts, size_t count, const char *fix) {
    char *shown = shown_text(session, parts, count);
    char *way_out = fix == NULL ? NULL : shown_text(session, &fix, 1);
    const char *line = shown == NULL ? OUT_OF_MEMORY : shown;
    int is_before = session->told == NULL;
    say_shown(session, line, way_out, 0);
    cJSON *kept = is_before ? noted_entry(line, way_out) : told_entry(line, way_out);
    if (kept != NULL && !cJSON_AddItemToArray(is_before ? session->told_before : session->told, kept)) {
        cJSON_Delete(kept);
    }
    spisor_memory_release(way_out);
    spisor_memory_release(shown);
}

void runtime_tell(const launch_session *session, const char *const *parts, size_t count) {
    runtime_tell_with_fix(session, parts, count, NULL);
}

void runtime_tell_again(const launch_session *session) {
    const cJSON *entry;
    if (!session->is_told_again) {
        return;
    }
    cJSON_ArrayForEach(entry, session->told) {
        say_shown(session, runtime_json_text(entry, "line"), runtime_json_text(entry, "fix"), 0);
    }
}

static void tell_line(const launch_session *session, const char *text, const char *more) {
    const char *parts[3] = {"spisor: ", text, more};
    runtime_tell(session, parts, 3);
}

static void say(launch_session *session, const char *language, const char *text) {
    cJSON_DeleteItemFromObjectCaseSensitive(session->said, language);
    if (cJSON_AddStringToObject(session->said, language, text) != NULL) {
        tell_line(session, text, "");
    }
}

static double whole_seconds(double milliseconds) {
    return ceil(milliseconds / 1000.0);
}

/** When language's layer is tried again and relied on, as wire has it now, into text. */
static void describe_return(const cJSON *wire, const char *language, char *text, size_t capacity) {
    double now = runtime_clock_milliseconds();
    double due = runtime_repair_time(wire, language, "due");
    double ready = runtime_repair_time(wire, language, "ready");
    double trial = runtime_wait_of(runtime_repair_probation(runtime_layer_ends(wire, language,
                                                                               runtime_now_milliseconds())));
    double left = isnan(ready) ? trial : ready + trial - now;
    double asked = runtime_repair_time(wire, language, "asked");
    if (asked > now) {
        snprintf(text, capacity, "; it is asked again in %g seconds", whole_seconds(asked - now));
    } else if (!isnan(ready) && left <= 0) {
        snprintf(text, capacity, "; it is ready and " JOINS_LATER);
    } else if (due > now) {
        snprintf(text, capacity, "; it is started again in %g seconds and used once it ran for %g seconds",
                 whole_seconds(due - now), whole_seconds(trial));
    } else if (left <= 0) {
        snprintf(text, capacity, "; it is %sused once it is ready",
                 isnan(runtime_repair_time(wire, language, "started")) ? "started again now and " : "");
    } else {
        snprintf(text, capacity, "; it was started again and is used once it ran for %g seconds more",
                 whole_seconds(left));
    }
}

/** Keeps that the user waits for language's layer and what they were told of it, "" for no more than that. */
static void await_return(launch_session *session, const char *language, const char *told) {
    cJSON_DeleteItemFromObjectCaseSensitive(session->said, language);
    (void)cJSON_AddStringToObject(session->said, language, told);
}

static int is_awaited(const launch_session *session, const char *language) {
    return is_told(session, language, "") || is_told(session, language, JOINS_LATER) ||
           is_told(session, language, TRIED_AGAIN);
}

/** Whether language's layer could not join and waits for the next try. */
static int is_to_be_tried_again(const cJSON *wire, const char *language) {
    return runtime_repair_of(wire, language) == RUNTIME_REPAIR_AGAIN &&
           !isnan(runtime_repair_time(wire, language, "replaces")) &&
           runtime_repair_time(wire, language, "asked") > runtime_clock_milliseconds();
}

static void tell_of_next_try(launch_session *session, const cJSON *wire, const char *language) {
    char when[64];
    double left = runtime_repair_time(wire, language, "asked") - runtime_clock_milliseconds();
    snprintf(when, sizeof when, "; it is tried again in %g seconds", whole_seconds(left));
    tell_line(session, runtime_json_text(runtime_repair_entry(wire, language), "text"), when);
    await_return(session, language, TRIED_AGAIN);
}

/** Whether language's layer has been ready for a moment and only waits for the front door to be left alone. */
static int is_held_back(const cJSON *wire, const char *language) {
    double ready = runtime_repair_time(wire, language, "ready");
    double trial = runtime_wait_of(runtime_repair_probation(runtime_layer_ends(wire, language,
                                                                               runtime_now_milliseconds())));
    return runtime_repair_of(wire, language) == RUNTIME_REPAIR_AGAIN &&
           runtime_clock_milliseconds() - ready > trial + HELD_BACK_MILLISECONDS;
}

/** Tells a window that was not told of the layer's end before what it goes on without too. */
static void tell_of_pause(launch_session *session, const cJSON *wire, const char *language) {
    if (!is_told(session, language, "")) {
        tell_line(session, runtime_json_text(runtime_repair_entry(wire, language), "text"),
                  "; it is ready again and " JOINS_LATER);
        await_return(session, language, JOINS_LATER);
        return;
    }
    char *names = joined_names(plugins_of(session, language, NULL), "all its plugins");
    const char *parts[5] = {"spisor: ", names == NULL ? "all its plugins" : names, " of ", session->loader_id,
                            " is ready and " JOINS_LATER};
    runtime_tell(session, parts, 5);
    spisor_memory_release(names);
    await_return(session, language, JOINS_LATER);
}

void runtime_say_what_is_back(launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        const char *language = runtime_json_text(layer, "language");
        if (is_held_back(wire, language) && !is_told(session, language, JOINS_LATER) &&
            !is_told(session, language, TRIED_AGAIN)) {
            tell_of_pause(session, wire, language);
        } else if (is_to_be_tried_again(wire, language) && !is_told(session, language, TRIED_AGAIN)) {
            tell_of_next_try(session, wire, language);
        }
        if (!is_awaited(session, language) || runtime_repair_of(wire, language) != RUNTIME_REPAIR_NONE ||
            runtime_has_not_joined(session, wire, layer) || !runtime_is_reached(session, wire, layer)) {
            continue;
        }
        char *names = joined_names(plugins_of(session, language, NULL), "all its plugins");
        const char *parts[5] = {"spisor: ", session->loader_id, " has ", names == NULL ? "all its plugins" : names, " now"};
        runtime_tell(session, parts, 5);
        spisor_memory_release(names);
        cJSON_DeleteItemFromObjectCaseSensitive(session->said, language);
    }
}

void runtime_say_what_is_paused(launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        const char *language = runtime_json_text(layer, "language");
        const char *text = runtime_json_text(runtime_repair_entry(wire, language), "text");
        char returns[160];
        if (runtime_repair_of(wire, language) == RUNTIME_REPAIR_AGAIN && text != NULL) {
            describe_return(wire, language, returns, sizeof returns);
            tell_line(session, text, returns);
            await_return(session, language, is_to_be_tried_again(wire, language) ? TRIED_AGAIN : "");
        }
    }
}

void runtime_say_what_is_away(launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        const char *language = runtime_json_text(layer, "language");
        const char *text = runtime_json_text(runtime_repair_entry(wire, language), "text");
        if (runtime_repair_of(wire, language) == RUNTIME_REPAIR_AWAY && text != NULL &&
            !is_told(session, language, text)) {
            say(session, language, text);
        }
    }
}
