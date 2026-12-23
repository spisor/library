#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_look.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "file_times.h"
#include "host_output.h"
#include "json_members.h"
#include "pause.h"
#include "process_alive.h"
#include "ready_timeout.h"
#include "session_joining.h"
#include "session_repairs.h"
#include "session_windows.h"
#include "terminal_question.h"

#define ENDING_MILLISECONDS 2000
#define POLL_MILLISECONDS 10
/** Long enough that one which joins at once is not told to wait. */
#define HELD_BACK_MILLISECONDS 1000
#define JOINS_LATER "joins at the next pause of some seconds between requests, as it would cut a running one"
#define TRIED_AGAIN "tried again"
/** What `said` keeps besides languages; no language has a space. */
#define UNREAD_WINDOWS "unread windows"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

const char *host_layer_identity(const cJSON *layer) {
    return runtime_json_text(layer, "hostId");
}

runtime_session_place host_session_place(const launch_session *session) {
    runtime_session_place place = {session->context->state, session->loader_id,
                                   runtime_json_text(cJSON_GetArrayItem(session->layers, 0), "language"),
                                   session->context->environment};
    return place;
}

static layer_life life_told_by(const cJSON *record) {
    return runtime_json_text(record, "refused") != NULL ? LAYER_ENDED
           : cJSON_IsTrue(member(record, "planned"))    ? LAYER_STARTING
                                                        : LAYER_READY;
}

/** @implNote A layer still starting has no turn yet to say it runs, so it is silent only once it was ready. */
static layer_life life_without_stamp(const cJSON *record) {
    layer_life told = life_told_by(record);
    return record == NULL                       ? LAYER_NONE
           : !runtime_is_writer_running(record) ? LAYER_ENDED
           : told == LAYER_READY                ? LAYER_SILENT
                                                : told;
}

static void take_proof_of_record(layer_look *look) {
    look->started = runtime_number_or_nan(look->record, "started");
    look->since = runtime_number_or_nan(look->record, "publishedAt");
}

/** Has look be of a process that is started and wrote no record yet, when there is one; 0 when memory runs out. */
static int look_for_unspoken(const launch_session *session, const char *identity, layer_look *look) {
    runtime_unspoken_start start;
    int out_of_memory = 0;
    if (runtime_find_unspoken_start(session->context->state, identity, &start, &out_of_memory)) {
        look->life = LAYER_STARTING;
        look->pid = start.pid;
        look->started = start.started;
        look->since = start.since;
    }
    return !out_of_memory;
}

static int look_without_stamp(const launch_session *session, const char *identity, layer_look *look) {
    int out_of_memory = 0;
    look->record = runtime_read_ready_record(session->context->state, identity, &out_of_memory);
    look->life = life_without_stamp(look->record);
    take_proof_of_record(look);
    if (look->life == LAYER_STARTING) {
        look->pid = runtime_number_or_nan(look->record, "pid");
    }
    return !out_of_memory;
}

/** @implNote One stuck before its first record never says it runs, so it is looked for by its start and not its stamp. */
int host_look_at_layer(const launch_session *session, const char *identity, layer_look *look) {
    runtime_session_layer read;
    *look = (layer_look){LAYER_NONE, 0, NULL, NAN, NAN};
    if (!runtime_read_session_layer(session->context->state, identity, &read)) {
        return 0;
    }
    look->pid = isnan(read.pid) ? 0 : read.pid;
    look->record = read.record;
    if (read.record != NULL) {
        look->life = life_told_by(read.record);
        take_proof_of_record(look);
        return 1;
    }
    look->life = look->pid != 0 ? LAYER_STARTING : LAYER_NONE;
    return look_for_unspoken(session, identity, look) &&
           (look->life == LAYER_STARTING || look_without_stamp(session, identity, look));
}

void host_end_look(layer_look *look) {
    cJSON_Delete(look->record);
    look->record = NULL;
}

int host_is_look_whole(const layer_look *look, const char *language, const cJSON *wire) {
    runtime_session_layer read = {look->pid, look->record};
    int runs = look->life == LAYER_STARTING || look->life == LAYER_READY;
    return runs && runtime_is_layer_whole(&read, language, member(wire, "endpoints"));
}

int host_end_looked_at(const layer_look *look) {
    double pid = look->record == NULL ? look->pid : runtime_number_or_nan(look->record, "pid");
    if (runtime_end_process(pid, look->started)) {
        double until = runtime_clock_milliseconds() + ENDING_MILLISECONDS;
        while (runtime_is_process(pid, look->started) && runtime_clock_milliseconds() < until) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
    }
    return look->started > 0 && !runtime_is_process(pid, look->started);
}

int host_is_held_by_others(const launch_session *session) {
    const cJSON *layer;
    int held = 0;
    cJSON_ArrayForEach(layer, session->layers) {
        int others = runtime_is_held_by_others(session->context->state, host_layer_identity(layer), session->holder);
        if (others < 0) {
            return -1;
        }
        held = held || others;
    }
    return held;
}

static void tell_of_unread_windows(const launch_session *session, const runtime_session_place *place) {
    char *folder = runtime_session_windows_folder(place);
    const char *parts[9] = {"spisor: which windows of ", session->loader_id, " are open cannot be read at ",
                            folder == NULL ? "its notes" : folder,
                            ", so its session goes on as if one was\nfix: close every window of ", session->loader_id,
                            ", then remove ", folder == NULL ? "them" : folder, "\n"};
    if (cJSON_GetObjectItemCaseSensitive(session->said, UNREAD_WINDOWS) == NULL &&
        cJSON_AddTrueToObject(session->said, UNREAD_WINDOWS) != NULL) {
        host_tell(session, parts, 9);
    }
    spisor_memory_release(folder);
}

int host_is_open_elsewhere(const launch_session *session) {
    runtime_session_place place = host_session_place(session);
    int held = host_is_held_by_others(session);
    runtime_noted_windows noted = held != 0 ? RUNTIME_WINDOWS_CLOSED : runtime_look_at_noted_windows(&place);
    if (noted == RUNTIME_WINDOWS_UNREADABLE) {
        tell_of_unread_windows(session, &place);
    }
    return held != 0                                ? held
           : noted == RUNTIME_WINDOWS_OUT_OF_MEMORY ? -1
                                                    : noted != RUNTIME_WINDOWS_CLOSED;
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
    char *joined = runtime_cache_text(&without, 1);
    const cJSON *plugin;
    cJSON_ArrayForEach(plugin, plugins) {
        const char *parts[3] = {joined, ", ", plugin->string};
        int first = plugin == plugins->child;
        char *longer = joined == NULL ? NULL : runtime_cache_text(first ? parts + 2 : parts, first ? 1 : 3);
        spisor_memory_release(joined);
        joined = longer;
    }
    return joined;
}

char *host_absence_text(const launch_session *session, layer_absence absence, const char *language, const cJSON *record,
                        const char *why) {
    const char *refused = runtime_json_text(record, "refused");
    char *names = joined_names(plugins_of(session, language, record), "some of its plugins");
    int stays = absence == ABSENT_FOR_GOOD;
    const char *parts[10] = {stays ? "until every window of " : "", session->loader_id,
                             stays ? " is closed, its session goes on without " : " goes on for now without ",
                             names, ": the ", language, " layer ", why, refused == NULL ? "" : ", since ",
                             refused == NULL ? "" : refused};
    char *text = names == NULL ? NULL : runtime_cache_text(parts, 10);
    spisor_memory_release(names);
    return text;
}

static int is_told(const launch_session *session, const char *language, const char *text) {
    const char *said = runtime_json_text(session->said, language);
    return said != NULL && strcmp(said, text) == 0;
}

void host_tell(const launch_session *session, const char *const *parts, size_t count) {
    for (size_t index = 0; index < count; index++) {
        host_write(1, parts[index]);
    }
    cJSON *lines = session->told == NULL ? session->told_before : session->told;
    char *text = lines == NULL ? NULL : runtime_cache_text(parts, count);
    cJSON *kept = text == NULL ? NULL : cJSON_CreateString(text);
    if (kept != NULL && !cJSON_AddItemToArray(lines, kept)) {
        cJSON_Delete(kept);
    }
    spisor_memory_release(text);
}

void host_tell_again(const launch_session *session) {
    const cJSON *text;
    if (!host_error_is_terminal()) {
        return;
    }
    cJSON_ArrayForEach(text, session->told) {
        host_write(1, text->valuestring);
    }
}

static void tell_line(const launch_session *session, const char *text, const char *more) {
    const char *parts[4] = {"spisor: ", text, more, "\n"};
    host_tell(session, parts, 4);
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
    double trial = host_wait_of(runtime_repair_probation(runtime_layer_ends(wire, language, runtime_now_milliseconds())));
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
    double trial = host_wait_of(runtime_repair_probation(runtime_layer_ends(wire, language, runtime_now_milliseconds())));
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
                            " is ready and " JOINS_LATER "\n"};
    host_tell(session, parts, 5);
    spisor_memory_release(names);
    await_return(session, language, JOINS_LATER);
}

void host_say_what_is_back(launch_session *session, const cJSON *wire) {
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
            host_has_not_joined(session, wire, layer) || !host_is_reached(session, wire, layer)) {
            continue;
        }
        char *names = joined_names(plugins_of(session, language, NULL), "all its plugins");
        const char *parts[5] = {"spisor: ", session->loader_id, " has ", names == NULL ? "all its plugins" : names, " now\n"};
        host_tell(session, parts, 5);
        spisor_memory_release(names);
        cJSON_DeleteItemFromObjectCaseSensitive(session->said, language);
    }
}

void host_say_what_is_paused(launch_session *session, const cJSON *wire) {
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

void host_say_what_is_away(launch_session *session, const cJSON *wire) {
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
