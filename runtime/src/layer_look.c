#include "layer_look.h"

#include <math.h>

#include "alive_stamp.h"
#include "json_members.h"
#include "session_layers.h"

static const cJSON *member(const cJSON *object, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(object, name);
}

static runtime_layer_life life_told_by(const cJSON *record) {
    return runtime_json_text(record, "refused") != NULL ? LAYER_ENDED
           : cJSON_IsTrue(member(record, "planned"))    ? LAYER_STARTING
                                                        : LAYER_READY;
}

/** @implNote A layer still starting has no turn yet to say it runs, so it is silent only once it was ready. */
static runtime_layer_life life_without_stamp(const cJSON *record) {
    runtime_layer_life told = life_told_by(record);
    return record == NULL                       ? LAYER_NONE
           : !runtime_is_writer_running(record) ? LAYER_ENDED
           : told == LAYER_READY                ? LAYER_SILENT
                                                : told;
}

static void take_proof_of_record(runtime_layer_look *look) {
    look->started = runtime_number_or_nan(look->record, "started");
    look->since = runtime_number_or_nan(look->record, "publishedAt");
}

/** Has look be of a process that is started and wrote no record yet, when there is one; 0 when memory runs out. */
static int look_for_unspoken(const char *state, const char *identity, runtime_layer_look *look) {
    runtime_unspoken_start start;
    int out_of_memory = 0;
    if (runtime_find_unspoken_start(state, identity, &start, &out_of_memory)) {
        look->life = LAYER_STARTING;
        look->pid = start.pid;
        look->started = start.started;
        look->since = start.since;
    }
    return !out_of_memory;
}

static int look_without_stamp(const char *state, const char *identity, runtime_layer_look *look) {
    int out_of_memory = 0;
    look->record = runtime_read_ready_record(state, identity, &out_of_memory);
    look->life = life_without_stamp(look->record);
    take_proof_of_record(look);
    if (look->life == LAYER_STARTING) {
        look->pid = runtime_number_or_nan(look->record, "pid");
    }
    return !out_of_memory;
}

/** @implNote One stuck before its first record never says it runs, so it is looked for by its start and not its stamp. */
int runtime_look_at_layer(const char *state, const char *identity, runtime_layer_look *look) {
    runtime_session_layer read;
    *look = (runtime_layer_look){LAYER_NONE, 0, NULL, NAN, NAN};
    if (!runtime_read_session_layer(state, identity, &read)) {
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
    return look_for_unspoken(state, identity, look) &&
           (look->life == LAYER_STARTING || look_without_stamp(state, identity, look));
}

void runtime_end_look(runtime_layer_look *look) {
    cJSON_Delete(look->record);
    look->record = NULL;
}

int runtime_is_look_whole(const runtime_layer_look *look, const char *language, const cJSON *wire) {
    runtime_session_layer read = {look->pid, look->record};
    int runs = look->life == LAYER_STARTING || look->life == LAYER_READY;
    return runs && runtime_is_layer_whole(&read, language, member(wire, "endpoints"));
}
