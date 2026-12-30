#include "run_records.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "alive_stamp.h"
#include "cache_folders.h"
#include "directory_tree.h"
#include "json_members.h"
#include "json_service.h"
#include "file_times.h"
#include "host_references.h"
#include "kept_format.h"
#include "process_alive.h"
#include "record_head.h"
#include "node_json_file.h"
#include "paths.h"
#include "spisor/file.h"
#include "spisor/javascript.h"
#include "cJSON.h"
#include "spisor/path.h"
#include "atomic.h"
#include "host_path.h"

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

/** The member of a record that names the plugin whose action the start runs; a start of any other kind has none. */
#define ACTION_MEMBER "action"

static unsigned long next_record_number(void) {
    static volatile long record_number = 0;
    return (unsigned long)runtime_atomic_increment(&record_number);
}

static char *runs_folder(const char *state, const char *host_id) {
    if (!runtime_is_plain_host_id(host_id)) {
        return NULL;
    }
    const char *segments[4] = {state, "bundles", "runs", host_id};
    return runtime_joined_segments(segments, 4);
}

/** The record's text, naming action unless it is NULL, stamped alive at `*now`, NULL for the current time. */
static char *record_text(const cJSON *run, const char *action, double check_milliseconds, const double *now) {
    cJSON *record = cJSON_CreateObject();
    double alive_at = floor(now == NULL ? runtime_now_milliseconds() : *now);
    double pid = (double)current_process_id();
    int built = record != NULL && runtime_add_record_head(record, pid, runtime_process_start(pid)) &&
                cJSON_AddNumberToObject(record, "aliveAt", alive_at) != NULL &&
                cJSON_AddNumberToObject(record, "checkMilliseconds", check_milliseconds) != NULL &&
                (action == NULL || cJSON_AddStringToObject(record, ACTION_MEMBER, action) != NULL) &&
                runtime_add_reference(record, "run", run);
    char *compact = built ? cJSON_PrintUnformatted(record) : NULL;
    cJSON_Delete(record);
    char *text = compact == NULL ? NULL : spisor_memory_allocate(strlen(compact) + 2);
    if (text != NULL) {
        snprintf(text, strlen(compact) + 2, "%s\n", compact);
    }
    cJSON_free(compact);
    return text;
}

static char *record_path(const char *folder) {
    char name[64];
    snprintf(name, sizeof name, "%d.%.0f-%lu.json", (int)current_process_id(), floor(runtime_now_milliseconds()),
             next_record_number());
    const char *segments[2] = {folder, name};
    return runtime_joined_segments(segments, 2);
}

/** Writes the record; 0 with *out_of_memory set to 1 when memory ran out building its text. */
static int write_record(const char *path, const cJSON *run, const char *action, double check_milliseconds,
                        const double *now, int *out_of_memory) {
    char *text = record_text(run, action, check_milliseconds, now);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY
                                        : spisor_replace_file(path, (const uint8_t *)text, strlen(text));
    *out_of_memory = status == SPISOR_OUT_OF_MEMORY;
    spisor_memory_release(text);
    return status == SPISOR_OK;
}

static char *record_start(const char *state, const char *host_id, const cJSON *run, const char *action,
                          double check_milliseconds, spisor_prepared_path *removal, int *out_of_memory) {
    char *folder = runs_folder(state, host_id);
    spisor_status made = folder == NULL ? SPISOR_REFUSED : spisor_make_directories(folder);
    char *path = made == SPISOR_OK ? record_path(folder) : NULL;
    spisor_status prepared = path == NULL ? SPISOR_REFUSED : spisor_prepare_path(path, removal);
    *out_of_memory = (folder == NULL && runtime_is_plain_host_id(host_id)) || made == SPISOR_OUT_OF_MEMORY ||
                     (made == SPISOR_OK && path == NULL) || prepared == SPISOR_OUT_OF_MEMORY;
    int written = prepared == SPISOR_OK && write_record(path, run, action, check_milliseconds, NULL, out_of_memory);
    spisor_memory_release(folder);
    if (!written) {
        if (prepared == SPISOR_OK) {
            spisor_release_prepared_path(removal);
        }
        spisor_memory_release(path);
        return NULL;
    }
    return path;
}

char *runtime_record_run(const char *state, const char *host_id, const cJSON *run, double check_milliseconds,
                         spisor_prepared_path *removal, int *out_of_memory) {
    return record_start(state, host_id, run, NULL, check_milliseconds, removal, out_of_memory);
}

char *runtime_record_action(const char *state, const char *host_id, const cJSON *run, const char *action,
                            spisor_prepared_path *removal, int *out_of_memory) {
    return record_start(state, host_id, run, action, RUNTIME_DEFAULT_CHECK_MILLISECONDS, removal, out_of_memory);
}

static int is_record_name(const char *name) {
    size_t length = strlen(name);
    return length > strlen(RUNTIME_JSON_EXTENSION) && strpbrk(name, "/\\") == NULL &&
           strcmp(name + length - strlen(RUNTIME_JSON_EXTENSION), RUNTIME_JSON_EXTENSION) == 0;
}

/** @implNote Compared after both are joined the same way, so the path answered earlier matches as given. */
int runtime_is_run_record_of(const char *state, const char *host_id, const char *record, int *out_of_memory) {
    int absolute = record != NULL && spisor_path_is_absolute(RUNTIME_HOST_IS_WINDOWS, record);
    char *folder = runs_folder(state, host_id);
    char *normal = absolute ? runtime_joined_segments(&record, 1) : NULL;
    size_t length = folder == NULL ? 0 : strlen(folder);
    int inside = folder != NULL && normal != NULL && strncmp(normal, folder, length) == 0 &&
                 (normal[length] == '/' || normal[length] == '\\') && is_record_name(normal + length + 1);
    *out_of_memory = (folder == NULL && runtime_is_plain_host_id(host_id)) || (absolute && normal == NULL);
    spisor_memory_release(normal);
    spisor_memory_release(folder);
    return inside;
}

/** Writes the record at path again, still naming the action it was written for; 0 as write_record. */
static int restamp_record(const char *path, const cJSON *run, double check_milliseconds, const double *now,
                          int *out_of_memory) {
    cJSON *before = runtime_read_node_json(path, out_of_memory);
    int written = !*out_of_memory && write_record(path, run, runtime_json_text(before, ACTION_MEMBER),
                                                  check_milliseconds, now, out_of_memory);
    cJSON_Delete(before);
    return written;
}

runtime_run_stamp runtime_stamp_run(const char *state, const char *host_id, const char *record, const cJSON *run,
                                    double check_milliseconds, const double *now) {
    int out_of_memory = 0;
    if (!runtime_is_run_record_of(state, host_id, record, &out_of_memory)) {
        return out_of_memory ? RUNTIME_RUN_OUT_OF_MEMORY : RUNTIME_RUN_NOT_A_RECORD;
    }
    char *folder = runs_folder(state, host_id);
    spisor_status made = folder == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    out_of_memory = made == SPISOR_OUT_OF_MEMORY;
    int stamped = made == SPISOR_OK && restamp_record(record, run, check_milliseconds, now, &out_of_memory);
    spisor_memory_release(folder);
    if (folder == NULL || out_of_memory) {
        return RUNTIME_RUN_OUT_OF_MEMORY;
    }
    return stamped ? RUNTIME_RUN_STAMPED : RUNTIME_RUN_UNWRITABLE;
}

/**
 * Whether the process that wrote the record still runs: the one of its id that started when it says. The stamp decides
 * only where one of the two starts is not known, since a machine that slept, or a window that hangs, stamps nothing.
 */
static int is_writer_running(const cJSON *record, double now) {
    double pid = runtime_number_or_nan(record, "pid");
    double started = runtime_number_or_nan(record, "started");
    double running = runtime_process_start(pid);
    if (started > 0 && running > 0) {
        return started == running;
    }
    return runtime_is_stamp_fresh(pid, runtime_number_or_nan(record, "aliveAt"),
                                  runtime_number_or_nan(record, "checkMilliseconds"), now);
}

static int is_live_record(const cJSON *record, double now) {
    return cJSON_IsObject(record) && runtime_is_version_map(cJSON_GetObjectItemCaseSensitive(record, "run")) &&
           is_writer_running(record, now);
}

/**
 * What the live records read so far say: what each runs, the processes that wrote them, each once, and has_newer. Those
 * of actions are passed over with leaves_out_actions.
 */
typedef struct live_records {
    int leaves_out_actions;
    cJSON *runs;
    cJSON *processes;
    int has_newer;
} live_records;

static int start_live_records(live_records *live) {
    live->leaves_out_actions = 0;
    live->runs = cJSON_CreateArray();
    live->processes = cJSON_CreateArray();
    live->has_newer = 0;
    return live->runs != NULL && live->processes != NULL;
}

static void free_live_records(live_records *live) {
    cJSON_Delete(live->processes);
    cJSON_Delete(live->runs);
}

static int add_process(cJSON *processes, double pid) {
    const cJSON *process;
    cJSON_ArrayForEach(process, processes) {
        if (process->valuedouble == pid) {
            return 1;
        }
    }
    cJSON *added = cJSON_CreateNumber(pid);
    if (added == NULL || !cJSON_AddItemToArray(processes, added)) {
        cJSON_Delete(added);
        return 0;
    }
    return 1;
}

static int is_passed_over(const live_records *live, const cJSON *record) {
    return live->leaves_out_actions && cJSON_GetObjectItemCaseSensitive(record, ACTION_MEMBER) != NULL;
}

/** Adds what record, which is live, says; 0 when memory runs out. */
static int add_known_run(live_records *live, cJSON *record) {
    if (is_passed_over(live, record)) {
        return 1;
    }
    cJSON *run = cJSON_DetachItemFromObjectCaseSensitive(record, "run");
    if (run == NULL || !cJSON_AddItemToArray(live->runs, run)) {
        cJSON_Delete(run);
        return 0;
    }
    return add_process(live->processes, runtime_number_or_nan(record, "pid"));
}

/**
 * Adds what the record at path says when it is live; deletes it otherwise, but for one a newer version wrote, which sets
 * has_newer. 0 when memory runs out.
 */
static int add_live_run(live_records *live, const char *path, double now) {
    size_t length = 0;
    spisor_read_outcome outcome;
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    if (bytes == NULL) {
        return outcome != SPISOR_READ_OUT_OF_MEMORY;
    }
    int out_of_memory;
    cJSON *record = runtime_parse_node_json(bytes, length, &out_of_memory);
    spisor_memory_release(bytes);
    int added = !out_of_memory;
    if (added && runtime_is_newer_running(record)) {
        live->has_newer = 1;
        added = add_process(live->processes, runtime_number_or_nan(record, "pid"));
    } else if (added && runtime_is_known_format(record) && is_live_record(record, now)) {
        added = add_known_run(live, record);
    } else if (added) {
        added = runtime_remove_file_entry(path) != RUNTIME_ENTRY_OUT_OF_MEMORY;
    }
    cJSON_Delete(record);
    return added;
}

static int add_host_runs(live_records *live, const char *state, const char *host, double now) {
    const char *segments[4] = {state, "bundles", "runs", host};
    cJSON *names = runtime_cache_json_names(segments, 4);
    int added = names != NULL;
    for (const cJSON *name = added ? names->child : NULL; added && name != NULL; name = name->next) {
        const char *file_segments[5] = {state, "bundles", "runs", host, name->valuestring};
        char *path = runtime_joined_segments(file_segments, 5);
        added = path != NULL && add_live_run(live, path, now);
        spisor_memory_release(path);
    }
    cJSON_Delete(names);
    return added;
}

/** The run of the record at path when it is live and process wrote it, else NULL, or with *out_of_memory set. */
static cJSON *run_written_by(const char *path, double process, int *out_of_memory) {
    cJSON *record = runtime_read_node_json(path, out_of_memory);
    int is_written = runtime_is_known_format(record) && is_live_record(record, runtime_now_milliseconds()) &&
                     runtime_number_or_nan(record, "pid") == process;
    cJSON *run = is_written ? cJSON_DetachItemFromObjectCaseSensitive(record, "run") : NULL;
    cJSON_Delete(record);
    return run;
}

cJSON *runtime_run_of_process(const char *state, const char *host_id, double process, int *out_of_memory) {
    const char *segments[4] = {state, "bundles", "runs", host_id};
    cJSON *names = runtime_cache_json_names(segments, 4);
    const cJSON *name;
    cJSON *run = NULL;
    *out_of_memory = names == NULL;
    cJSON_ArrayForEach(name, names) {
        const char *file_segments[5] = {state, "bundles", "runs", host_id, name->valuestring};
        char *path = runtime_joined_segments(file_segments, 5);
        *out_of_memory = path == NULL;
        run = path == NULL ? NULL : run_written_by(path, process, out_of_memory);
        spisor_memory_release(path);
        if (run != NULL || *out_of_memory) {
            break;
        }
    }
    cJSON_Delete(names);
    return run;
}

static cJSON *live_runs(const char *state, double now, int leaves_out_actions, int *has_newer) {
    const char *segments[3] = {state, "bundles", "runs"};
    cJSON *hosts = runtime_cache_folder_names(segments, 3);
    live_records live;
    int added = start_live_records(&live) && hosts != NULL;
    live.leaves_out_actions = leaves_out_actions;
    for (const cJSON *host = added ? hosts->child : NULL; added && host != NULL; host = host->next) {
        added = add_host_runs(&live, state, host->valuestring, now);
    }
    *has_newer = live.has_newer;
    cJSON *runs = live.runs;
    live.runs = added ? NULL : runs;
    free_live_records(&live);
    cJSON_Delete(hosts);
    return added ? runs : NULL;
}

cJSON *runtime_live_runs(const char *state, double now, int *has_newer) {
    return live_runs(state, now, 0, has_newer);
}

cJSON *runtime_live_runs_but_actions(const char *state, double now, int *has_newer) {
    return live_runs(state, now, 1, has_newer);
}

/** Whether a live record of host adds to live, or a newer version's; -1 when memory runs out. */
static int is_host_running(live_records *live, const char *state, const char *host, double now) {
    int runs_before = cJSON_GetArraySize(live->runs);
    live->has_newer = 0;
    if (!add_host_runs(live, state, host, now)) {
        return -1;
    }
    return live->has_newer || cJSON_GetArraySize(live->runs) > runs_before;
}

cJSON *runtime_running_hosts(const char *state, double now, cJSON **processes) {
    const char *segments[3] = {state, "bundles", "runs"};
    cJSON *hosts = runtime_cache_folder_names(segments, 3);
    cJSON *running = cJSON_CreateArray();
    live_records live;
    int is_running = start_live_records(&live) && hosts != NULL && running != NULL ? 0 : -1;
    while (is_running != -1 && hosts->child != NULL) {
        cJSON *host = cJSON_DetachItemViaPointer(hosts, hosts->child);
        is_running = is_host_running(&live, state, host->valuestring, now);
        if (is_running != 1 || !cJSON_AddItemToArray(running, host)) {
            cJSON_Delete(host);
        }
    }
    cJSON_Delete(hosts);
    if (is_running == -1) {
        cJSON_Delete(running);
        running = NULL;
    }
    *processes = running == NULL ? NULL : live.processes;
    live.processes = running == NULL ? live.processes : NULL;
    free_live_records(&live);
    return running;
}

int runtime_has_newer_run(const char *state, const char *host_id) {
    live_records live;
    int read = start_live_records(&live) && add_host_runs(&live, state, host_id, runtime_now_milliseconds());
    free_live_records(&live);
    return read ? live.has_newer : -1;
}

spisor_status runtime_remove_run_records(const char *state, const char *host_id) {
    int has_newer = runtime_has_newer_run(state, host_id);
    if (has_newer != 0) {
        return has_newer > 0 ? SPISOR_REFUSED : SPISOR_OUT_OF_MEMORY;
    }
    char *folder = runs_folder(state, host_id);
    spisor_status removed = folder == NULL ? SPISOR_OUT_OF_MEMORY : runtime_remove_tree(folder);
    spisor_memory_release(folder);
    return removed;
}

spisor_status runtime_remove_run_record(const char *state, const char *host_id, const char *record) {
    int out_of_memory = 0;
    if (!runtime_is_run_record_of(state, host_id, record, &out_of_memory)) {
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    }
    runtime_entry_outcome removed = runtime_remove_file_entry(record);
    return removed == RUNTIME_ENTRY_DONE          ? SPISOR_OK
           : removed == RUNTIME_ENTRY_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                    : SPISOR_REFUSED;
}
