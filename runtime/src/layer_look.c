#include "layer_look.h"

#include <math.h>

#include "alive_stamp.h"
#include "json_members.h"
#include "process_alive.h"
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

/** Has look be of a process that runs and had no record of its own when it was read. */
static void take_unrecorded(runtime_layer_look *look, const runtime_session_layer *read) {
    look->life = LAYER_STARTING;
    look->pid = read->named;
    look->started = read->started;
    look->since = read->since;
}

/**
 * Has look be what the layer's last record tells of one that has not said lately that it runs.
 *
 * @implNote One that leaves has its holders name nobody before it ends, and whoever is started after it is named there.
 */
static void take_recorded(runtime_layer_look *look, cJSON *record, double writer, double named) {
    look->record = record;
    look->life = life_without_stamp(record);
    look->is_last_started = isnan(named) || writer == named;
    take_proof_of_record(look);
    if (look->life == LAYER_STARTING) {
        look->pid = writer;
    }
}

/**
 * Looks at a layer that has not said lately that it runs; 0 when memory runs out.
 *
 * @implNote One stuck before its first record never says it runs, so it is looked for by its start and not its stamp.
 */
static int look_at_unheard(const char *state, const char *identity, const runtime_session_layer *read,
                           runtime_layer_look *look) {
    int out_of_memory = 0;
    cJSON *record = runtime_read_ready_record(state, identity, &out_of_memory);
    double writer = runtime_number_or_nan(record, "pid");
    if (out_of_memory) {
        return 0;
    }
    if (writer != read->named && runtime_is_process(read->named, read->started)) {
        take_unrecorded(look, read);
        cJSON_Delete(record);
    } else {
        take_recorded(look, record, writer, read->named);
    }
    return 1;
}

/** @implNote Each file is read once: of two readings with a write in between, both may be right and neither the layer. */
int runtime_look_at_layer(const char *state, const char *identity, runtime_layer_look *look) {
    runtime_session_layer read;
    *look = (runtime_layer_look){LAYER_NONE, 0, NULL, NAN, NAN, 0};
    if (!runtime_read_session_layer(state, identity, &read)) {
        return 0;
    }
    look->pid = isnan(read.pid) ? 0 : read.pid;
    look->record = read.record;
    if (read.is_newer) {
        look->life = LAYER_NEWER;
        return 1;
    }
    if (read.record != NULL) {
        look->life = life_told_by(read.record);
        take_proof_of_record(look);
        return 1;
    }
    if (look->pid != 0) {
        take_unrecorded(look, &read);
        return 1;
    }
    return look_at_unheard(state, identity, &read, look);
}

void runtime_end_look(runtime_layer_look *look) {
    cJSON_Delete(look->record);
    look->record = NULL;
}

int runtime_is_look_whole(const runtime_layer_look *look, const char *language, const cJSON *wire) {
    runtime_session_layer read = {.pid = look->pid, .record = look->record};
    int runs = look->life == LAYER_STARTING || look->life == LAYER_READY;
    if (look->life == LAYER_NEWER) {
        return 1;
    }
    return runs && runtime_is_layer_whole(&read, language, member(wire, "endpoints"));
}
