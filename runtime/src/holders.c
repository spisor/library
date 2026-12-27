#include "holders.h"
#include "allocation.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alive_stamp.h"
#include "cache_folders.h"
#include "refusal_json.h"
#include "directory_tree.h"
#include "file_times.h"
#include "host_references.h"
#include "json_service.h"
#include "kept_format.h"
#include "record_head.h"
#include "node_json_file.h"
#include "process_alive.h"
#include "spisor/file.h"
#include "host_path.h"
#include "thread.h"

/** The most characters cJSON prints for one number, its print buffer's size. */
#define NUMBER_TEXT_WIDTH 26
/** The bytes cJSON_PrintPreallocated asks for beyond the text, since it cannot measure a number before printing it. */
#define PREALLOCATED_SLACK 5

runtime_holders_record runtime_no_holders(void) {
    runtime_holders_record none = {NAN, NAN, NAN, NULL, 0, NAN, NULL, NAN};
    return none;
}

void runtime_stamp_holders(runtime_holders_record *record, double at) {
    record->alive_at = floor(at);
    record->alive_awake = floor(runtime_clock_milliseconds());
}

void runtime_free_holders(runtime_holders_record *record) {
    spisor_memory_release(record->holders);
    spisor_memory_release(record->holder_starts);
    *record = runtime_no_holders();
}

char *runtime_processes_folder(const char *state) {
    const char *segments[2] = {state, RUNTIME_PROCESSES_FOLDER};
    return runtime_joined_segments(segments, 2);
}

char *runtime_holders_path(const char *state, const char *host_id, const char *extension, char **problem) {
    *problem = NULL;
    char *folder = runtime_processes_folder(state);
    char *json = folder == NULL ? NULL : runtime_host_file_path(folder, host_id, "processes", problem);
    spisor_memory_release(folder);
    if (json == NULL || strcmp(extension, RUNTIME_JSON_EXTENSION) == 0) {
        return json;
    }
    const char *parts[2] = {json, extension};
    json[strlen(json) - strlen(RUNTIME_JSON_EXTENSION)] = 0;
    char *path = spisor_joined_text(parts, 2);
    spisor_memory_release(json);
    return path;
}

/** Node's Number.isInteger(value) && value > 0, the shape of a pid. */
static int is_pid(const cJSON *value) {
    return cJSON_IsNumber(value) && isfinite(value->valuedouble) && value->valuedouble > 0 &&
           floor(value->valuedouble) == value->valuedouble;
}

static int every_holder_is_pid(const cJSON *holders) {
    for (const cJSON *holder = holders->child; holder != NULL; holder = holder->next) {
        if (!is_pid(holder)) {
            return 0;
        }
    }
    return 1;
}

static int every_start_is_number(const cJSON *starts) {
    const cJSON *start;
    cJSON_ArrayForEach(start, starts) {
        if (!cJSON_IsNumber(start)) {
            return 0;
        }
    }
    return 1;
}

static int is_holders_record(const cJSON *value) {
    const cJSON *holders = cJSON_GetObjectItemCaseSensitive(value, "holders");
    const cJSON *starts = cJSON_GetObjectItemCaseSensitive(value, "holderStarts");
    return cJSON_IsObject(value) && cJSON_IsArray(holders) && every_holder_is_pid(holders) && cJSON_IsArray(starts) &&
           cJSON_GetArraySize(starts) == cJSON_GetArraySize(holders) && every_start_is_number(starts);
}

static int append_holder(runtime_holders_record *record, double holder, double start) {
    double *holders = spisor_memory_reallocate(record->holders, (record->count + 1) * sizeof *holders);
    record->holders = holders == NULL ? record->holders : holders;
    if (holders == NULL) {
        return 0;
    }
    double *starts = spisor_memory_reallocate(record->holder_starts, (record->count + 1) * sizeof *starts);
    if (starts == NULL) {
        return 0;
    }
    record->holder_starts = starts;
    holders[record->count] = holder;
    starts[record->count++] = start;
    return 1;
}

static int copy_record(const cJSON *value, runtime_holders_record *record) {
    const cJSON *pid = cJSON_GetObjectItemCaseSensitive(value, "pid");
    const cJSON *holders = cJSON_GetObjectItemCaseSensitive(value, "holders");
    const cJSON *start = cJSON_GetObjectItemCaseSensitive(value, "holderStarts")->child;
    record->pid = is_pid(pid) ? pid->valuedouble : NAN;
    record->alive_at = runtime_number_or_nan(value, "aliveAt");
    record->alive_awake = runtime_number_or_nan(value, "aliveAwake");
    record->check_milliseconds = runtime_number_or_nan(value, "checkMilliseconds");
    record->process_start = runtime_number_or_nan(value, "started");
    for (const cJSON *holder = holders->child; holder != NULL; holder = holder->next) {
        if (!append_holder(record, holder->valuedouble, start->valuedouble)) {
            return 0;
        }
        start = start->next;
    }
    return 1;
}

int runtime_holders_of(const cJSON *value, runtime_holders_record *record) {
    *record = runtime_no_holders();
    if (is_holders_record(value) && !copy_record(value, record)) {
        runtime_free_holders(record);
        return 0;
    }
    return 1;
}

int runtime_read_holders(const char *path, runtime_holders_record *record) {
    int out_of_memory;
    cJSON *value = runtime_read_node_json(path, &out_of_memory);
    int read = runtime_holders_of(runtime_is_known_format(value) ? value : NULL, record) && !out_of_memory &&
               !runtime_is_newer_running(value);
    cJSON_Delete(value);
    return read;
}

static cJSON *number_or_null(double value) {
    return isnan(value) ? cJSON_CreateNull() : cJSON_CreateNumber(value);
}

/** Adds the count numbers as name, all 0 for NULL; 0 when memory runs out. */
static int add_numbers(cJSON *object, const char *name, const double *numbers, size_t count) {
    cJSON *array = cJSON_AddArrayToObject(object, name);
    int added = array != NULL;
    for (size_t index = 0; added && index < count; index++) {
        cJSON *number = cJSON_CreateNumber(numbers == NULL ? 0 : numbers[index]);
        added = number != NULL && cJSON_AddItemToArray(array, number);
        if (!added) {
            cJSON_Delete(number);
        }
    }
    return added;
}

static cJSON *record_tree(const runtime_holders_record *record) {
    cJSON *object = cJSON_CreateObject();
    int built = object != NULL && runtime_add_record_head(object, record->pid, record->process_start) &&
                runtime_add_owned(object, "aliveAt", number_or_null(record->alive_at)) &&
                runtime_add_owned(object, "aliveAwake", number_or_null(record->alive_awake)) &&
                runtime_add_owned(object, "checkMilliseconds", number_or_null(record->check_milliseconds)) &&
                add_numbers(object, "holders", record->holders, record->count) &&
                add_numbers(object, "holderStarts", record->holder_starts, record->count);
    if (!built) {
        cJSON_Delete(object);
        return NULL;
    }
    return object;
}

static char *record_text(const runtime_holders_record *record) {
    cJSON *object = record_tree(record);
    char *compact = object == NULL ? NULL : cJSON_PrintUnformatted(object);
    cJSON_Delete(object);
    const char *parts[2] = {compact, "\n"};
    char *text = compact == NULL ? NULL : spisor_joined_text(parts, 2);
    cJSON_free(compact);
    return text;
}

static spisor_status make_parent(const char *path) {
    char *parent = spisor_memory_allocate(strlen(path) + 1);
    if (parent == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    memcpy(parent, path, strlen(path) + 1);
    char *slash = strrchr(parent, '/');
    char *backslash = strrchr(parent, '\\');
    char *last = backslash != NULL && (slash == NULL || backslash > slash) ? backslash : slash;
    if (last != NULL) {
        *last = 0;
    }
    spisor_status made = last == NULL ? SPISOR_OK : spisor_make_directories(parent);
    spisor_memory_release(parent);
    return made;
}

spisor_status runtime_write_holders(const char *path, const runtime_holders_record *record) {
    if (isnan(record->pid) && record->count == 0) {
        runtime_entry_outcome removed = runtime_remove_file_entry(path);
        return removed == RUNTIME_ENTRY_DONE            ? SPISOR_OK
               : removed == RUNTIME_ENTRY_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                        : SPISOR_REFUSED;
    }
    spisor_status made = make_parent(path);
    if (made != SPISOR_OK) {
        return made;
    }
    char *text = record_text(record);
    if (text == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    spisor_status written = spisor_replace_file(path, (const uint8_t *)text, strlen(text));
    spisor_memory_release(text);
    return written;
}

int runtime_draft_started_host(const runtime_holders_record *record, runtime_holders_draft *draft) {
    runtime_holders_record started = *record;
    started.pid = 0;
    started.alive_at = 0;
    started.alive_awake = 0;
    started.check_milliseconds = NAN;
    started.process_start = 1;
    draft->tree = record_tree(&started);
    char *printed = draft->tree == NULL ? NULL : cJSON_PrintUnformatted(draft->tree);
    draft->capacity = printed == NULL ? 0 : strlen(printed) + 4 * NUMBER_TEXT_WIDTH + PREALLOCATED_SLACK + 2;
    cJSON_free(printed);
    draft->text = draft->capacity == 0 ? NULL : spisor_memory_allocate(draft->capacity);
    if (draft->text == NULL) {
        runtime_free_holders_draft(draft);
        return 0;
    }
    return 1;
}

int runtime_print_started_host(runtime_holders_draft *draft, double pid, double process_start) {
    (void)cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(draft->tree, "pid"), pid);
    (void)cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(draft->tree, "aliveAt"), floor(runtime_now_milliseconds()));
    (void)cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(draft->tree, "aliveAwake"),
                               floor(runtime_clock_milliseconds()));
    (void)cJSON_SetNumberValue(cJSON_GetObjectItemCaseSensitive(draft->tree, "started"), process_start);
    if (!cJSON_PrintPreallocated(draft->tree, draft->text, (int)draft->capacity - 1, 0)) {
        return 0;
    }
    size_t length = strlen(draft->text);
    draft->text[length] = '\n';
    draft->text[length + 1] = '\0';
    return 1;
}

spisor_status runtime_write_holders_draft(const char *path, const runtime_holders_draft *draft) {
    return spisor_replace_file(path, (const uint8_t *)draft->text, strlen(draft->text));
}

void runtime_free_holders_draft(runtime_holders_draft *draft) {
    cJSON_Delete(draft->tree);
    spisor_memory_release(draft->text);
    draft->tree = NULL;
    draft->text = NULL;
    draft->capacity = 0;
}

static int is_holder_running(const runtime_holders_record *record, size_t index) {
    return runtime_may_be_process(record->holders[index],
                                  record->holder_starts == NULL ? 0 : record->holder_starts[index]);
}

void runtime_keep_live_holders(runtime_holders_record *record, double dropped) {
    size_t kept = 0;
    for (size_t index = 0; index < record->count; index++) {
        if (record->holders[index] != dropped && is_holder_running(record, index)) {
            record->holders[kept] = record->holders[index];
            if (record->holder_starts != NULL) {
                record->holder_starts[kept] = record->holder_starts[index];
            }
            kept++;
        }
    }
    record->count = kept;
}

int runtime_add_holder(runtime_holders_record *record, double holder) {
    return append_holder(record, holder, runtime_process_start(holder));
}
