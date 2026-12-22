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
#include "process_alive.h"
#include "session_repairs.h"
#include "terminal_question.h"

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

int host_look_at_layer(const launch_session *session, const char *identity, layer_look *look) {
    runtime_session_layer read;
    int out_of_memory = 0;
    memset(look, 0, sizeof *look);
    if (!runtime_read_session_layer(session->context->state, identity, &read)) {
        return 0;
    }
    look->pid = isnan(read.pid) ? 0 : read.pid;
    look->record = read.record;
    if (read.record != NULL) {
        look->life = life_told_by(read.record);
        return 1;
    }
    if (look->pid != 0) {
        look->life = LAYER_STARTING;
        return 1;
    }
    look->record = runtime_read_ready_record(session->context->state, identity, &out_of_memory);
    look->life = life_without_stamp(look->record);
    if (look->life == LAYER_STARTING) {
        look->pid = runtime_number_or_nan(look->record, "pid");
    }
    return !out_of_memory;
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

void host_end_looked_at(const layer_look *look) {
    runtime_end_process(runtime_number_or_nan(look->record, "pid"), runtime_number_or_nan(look->record, "started"));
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
    double trial = runtime_repair_probation(runtime_layer_ends(wire, language, runtime_now_milliseconds()));
    double left = isnan(ready) ? trial : ready + trial - now;
    if (due > now) {
        snprintf(text, capacity, "; it is started again in %g seconds and used once it ran for %g seconds",
                 whole_seconds(due - now), whole_seconds(trial));
    } else if (left <= 0) {
        snprintf(text, capacity, "; it is started again now and used once it is ready");
    } else {
        snprintf(text, capacity, "; it was started again and is used once it ran for %g seconds more",
                 whole_seconds(left));
    }
}

void host_say_what_is_paused(const launch_session *session, const cJSON *wire) {
    const cJSON *layer;
    cJSON_ArrayForEach(layer, session->layers) {
        const char *language = runtime_json_text(layer, "language");
        const char *text = runtime_json_text(runtime_repair_entry(wire, language), "text");
        char returns[160];
        if (runtime_repair_of(wire, language) == RUNTIME_REPAIR_AGAIN && text != NULL) {
            describe_return(wire, language, returns, sizeof returns);
            tell_line(session, text, returns);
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
