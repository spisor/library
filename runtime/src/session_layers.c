#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_layers.h"
#include "allocation.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "cache_folders.h"
#include "file_times.h"
#include "holders.h"
#include "json_members.h"
#include "kept_format.h"
#include "node_json_file.h"
#include "pause.h"
#include "process_alive.h"
#include "session_endpoint.h"
#include "spisor/file.h"
#include "thread.h"

#define READY_EXTENSION ".ready.json"
#define READ_MILLISECONDS 25
#define READ_PAUSE_MILLISECONDS 5

/**
 * The bytes at path; NULL when none are there, *is_unread then set when a file stands there that could not be read.
 *
 * @implNote Tried again while a file stands there unread, since Windows refuses a reader for the moment another process
 * replaces the file, and a layer read as absent for that moment would be replaced under a window it serves. No longer
 * than such a moment, as a launch reads many files in the time it has and Windows alone may take a second for one try.
 */
static uint8_t *read_replaced(const char *path, size_t *length, int *is_unread, int *out_of_memory) {
    double until = runtime_clock_milliseconds() + READ_MILLISECONDS;
    spisor_read_outcome outcome;
    uint8_t *bytes = spisor_read_file_reporting(path, length, &outcome);
    while (bytes == NULL && outcome != SPISOR_READ_OUT_OF_MEMORY && runtime_clock_milliseconds() < until &&
           spisor_probe_file(path) != SPISOR_FILE_MISSING) {
        runtime_pause_milliseconds(READ_PAUSE_MILLISECONDS);
        bytes = spisor_read_file_reporting(path, length, &outcome);
    }
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    *is_unread = bytes == NULL && !*out_of_memory && spisor_probe_file(path) != SPISOR_FILE_MISSING;
    return bytes;
}

/** The JSON a file of the layer of identity holds, NULL for none, one that is broken for good included. */
static cJSON *read_process_file(const char *state, const char *identity, const char *extension, int *is_unread,
                                int *out_of_memory) {
    char *problem = NULL;
    char *path = runtime_holders_path(state, identity, extension, &problem);
    size_t length = 0;
    *is_unread = 0;
    *out_of_memory = path == NULL && problem == NULL;
    uint8_t *bytes = path == NULL ? NULL : read_replaced(path, &length, is_unread, out_of_memory);
    cJSON *read = bytes == NULL ? NULL : runtime_parse_node_json(bytes, length, out_of_memory);
    spisor_memory_release(bytes);
    spisor_memory_release(problem);
    spisor_memory_release(path);
    return read;
}

static cJSON *read_holders(const char *state, const char *identity, int *out_of_memory) {
    int is_unread = 0;
    return read_process_file(state, identity, RUNTIME_JSON_EXTENSION, &is_unread, out_of_memory);
}

static int copy_number(cJSON *record, const cJSON *written, const char *name) {
    double number = runtime_number_or_nan(written, name);
    return isnan(number) || cJSON_AddNumberToObject(record, name, number) != NULL;
}

/** What stands in for a ready record a newer version wrote: its writer, refusing whoever asks; NULL out of memory. */
static cJSON *newer_ready_record(const cJSON *written) {
    cJSON *record = cJSON_CreateObject();
    int built = record != NULL && copy_number(record, written, "pid") && copy_number(record, written, "started") &&
                copy_number(record, written, "publishedAt") && cJSON_AddTrueToObject(record, "waits") != NULL &&
                cJSON_AddTrueToObject(record, "stays") != NULL &&
                cJSON_AddStringToObject(record, "refused", "its ready record was written by a newer version") != NULL &&
                cJSON_AddStringToObject(record, "fix", RUNTIME_NEWER_FORMAT_FIX) != NULL;
    if (!built) {
        cJSON_Delete(record);
        record = NULL;
    }
    return record;
}

cJSON *runtime_read_ready_record(const char *state, const char *identity, int *out_of_memory) {
    int is_unread = 0;
    cJSON *record = read_process_file(state, identity, READY_EXTENSION, &is_unread, out_of_memory);
    if (runtime_is_known_format(record)) {
        return record;
    }
    cJSON *newer = newer_ready_record(record);
    cJSON_Delete(record);
    *out_of_memory = newer == NULL;
    return newer;
}

static double running_pid(const cJSON *holders) {
    runtime_holders_record named = runtime_no_holders();
    named.pid = runtime_number_or_nan(holders, "pid");
    named.alive_at = runtime_number_or_nan(holders, "aliveAt");
    named.check_milliseconds = runtime_number_or_nan(holders, "checkMilliseconds");
    named.process_start = runtime_number_or_nan(holders, "processStart");
    return runtime_is_recorded_host_running(&named, runtime_now_milliseconds()) ? named.pid : NAN;
}

int runtime_read_session_layer(const char *state, const char *identity, runtime_session_layer *layer) {
    int out_of_memory = 0;
    cJSON *holders = read_holders(state, identity, &out_of_memory);
    layer->pid = running_pid(holders);
    layer->named = runtime_number_or_nan(holders, "pid");
    layer->started = runtime_number_or_nan(holders, "processStart");
    layer->since = runtime_number_or_nan(holders, "aliveAt");
    layer->record = out_of_memory || isnan(layer->pid) ? NULL : runtime_read_ready_record(state, identity, &out_of_memory);
    cJSON_Delete(holders);
    if (layer->record != NULL && runtime_number_or_nan(layer->record, "pid") != layer->pid) {
        cJSON_Delete(layer->record);
        layer->record = NULL;
    }
    if (out_of_memory) {
        runtime_free_session_layer(layer);
    }
    return !out_of_memory;
}

/** The layer of identity with those of its holders that still run, but for without; 0 when memory runs out. */
static int read_running_holders(const char *state, const char *identity, double without,
                                runtime_holders_record *record, int *is_unread) {
    int out_of_memory = 0;
    cJSON *holders = read_process_file(state, identity, RUNTIME_JSON_EXTENSION, is_unread, &out_of_memory);
    int read = runtime_holders_of(holders, record) && !out_of_memory;
    *is_unread = *is_unread || !runtime_is_known_format(holders);
    cJSON_Delete(holders);
    runtime_keep_live_holders(record, without);
    return read;
}

int runtime_is_held_by_others(const char *state, const char *identity, double holder) {
    runtime_holders_record record;
    int is_unread = 0;
    int held = read_running_holders(state, identity, holder, &record, &is_unread) ? is_unread || record.count > 0 : -1;
    runtime_free_holders(&record);
    return held;
}

int runtime_is_held_by(const char *state, const char *identity, double holder) {
    runtime_holders_record record;
    int is_unread = 0;
    int held = !read_running_holders(state, identity, NAN, &record, &is_unread) || isnan(record.pid);
    for (size_t index = 0; index < record.count; index++) {
        held = held || record.holders[index] == holder;
    }
    runtime_free_holders(&record);
    return held;
}

void runtime_free_session_layer(runtime_session_layer *layer) {
    cJSON_Delete(layer->record);
    *layer = (runtime_session_layer){NAN, NULL, NAN, NAN, NAN};
}

const cJSON *runtime_layer_session(const runtime_session_layer *layer) {
    return cJSON_GetObjectItemCaseSensitive(layer->record, "session");
}

int runtime_is_layer_refused(const runtime_session_layer *layer) {
    return runtime_json_text(layer->record, "refused") != NULL;
}

int runtime_is_layer_ready(const runtime_session_layer *layer) {
    return layer->record != NULL && !runtime_is_layer_refused(layer) &&
           !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(layer->record, "planned"));
}

static int names_endpoint(const cJSON *endpoints, const char *endpoint) {
    const cJSON *each;
    cJSON_ArrayForEach(each, endpoints) {
        const char *named = cJSON_GetStringValue(each);
        if (named != NULL && endpoint != NULL && strcmp(named, endpoint) == 0) {
            return 1;
        }
    }
    return 0;
}

static int is_same_or_none(const char *left, const char *right) {
    return left == NULL || right == NULL ? left == right : strcmp(left, right) == 0;
}

int runtime_is_layer_listening(const runtime_session_layer *layer) {
    const cJSON *session = runtime_layer_session(layer);
    const char *listens = runtime_json_text(session, "listens");
    return listens == NULL || !runtime_is_layer_ready(layer) ||
           cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(session, "uncrossed")) || runtime_is_endpoint_open(listens);
}

int runtime_is_layer_whole(const runtime_session_layer *layer, const char *language, const cJSON *endpoints) {
    const cJSON *session = runtime_layer_session(layer);
    const char *listens = runtime_json_text(session, "listens");
    const cJSON *import;
    if (layer->record == NULL) {
        return layer->pid > 0;
    }
    if (runtime_is_layer_refused(layer) || !is_same_or_none(listens, runtime_json_text(endpoints, language))) {
        return 0;
    }
    cJSON_ArrayForEach(import, cJSON_GetObjectItemCaseSensitive(session, "imports")) {
        if (!names_endpoint(endpoints, cJSON_GetStringValue(import))) {
            return 0;
        }
    }
    return runtime_is_layer_listening(layer);
}

int runtime_is_writer_running(const cJSON *record) {
    double pid = runtime_number_or_nan(record, "pid");
    double started = runtime_number_or_nan(record, "started");
    return isnan(started) ? runtime_process_is_alive(pid) : runtime_is_process(pid, started);
}

int runtime_requires_endpoint(const runtime_session_layer *layer, const char *endpoint) {
    return names_endpoint(cJSON_GetObjectItemCaseSensitive(runtime_layer_session(layer), "required"), endpoint);
}

int runtime_imports_from(const char *state, const char *identity, const char *endpoint) {
    int out_of_memory = 0;
    cJSON *record = runtime_read_ready_record(state, identity, &out_of_memory);
    const cJSON *session = cJSON_GetObjectItemCaseSensitive(record, "session");
    int imports = out_of_memory || (runtime_is_writer_running(record) &&
                                    names_endpoint(cJSON_GetObjectItemCaseSensitive(session, "imports"), endpoint));
    cJSON_Delete(record);
    return imports;
}
