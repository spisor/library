#include "session_look.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "cache_refusal.h"
#include "host_output.h"
#include "json_members.h"
#include "process_alive.h"
#include "session_repairs.h"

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
    return runs && (look->record == NULL || runtime_is_layer_whole(&read, language, member(wire, "endpoints")));
}

void host_end_looked_at(const layer_look *look) {
    runtime_end_process(runtime_number_or_nan(look->record, "pid"), runtime_number_or_nan(look->record, "started"));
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

char *host_absence_text(const launch_session *session, const char *language, const cJSON *record, const char *why) {
    const cJSON *plugins = member(member(member(record, "session"), "run"), "plugins");
    const char *refused = runtime_json_text(record, "refused");
    char *names = joined_names(plugins, "some of its plugins");
    const char *parts[10] = {"until every window of ", session->loader_id, " is closed, its session goes on without ",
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

static void say(launch_session *session, const char *language, const char *text) {
    cJSON_DeleteItemFromObjectCaseSensitive(session->said, language);
    if (cJSON_AddStringToObject(session->said, language, text) != NULL) {
        host_write(1, "spisor: ");
        host_write(1, text);
        host_write(1, "\n");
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
