#include "install_holds.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "active_set.h"
#include "alive_stamp.h"
#include "allocation.h"
#include "atomic.h"
#include "cache_folders.h"
#include "file_times.h"
#include "directory_tree.h"
#include "host_references.h"
#include "json_service.h"
#include "kept_format.h"
#include "process_alive.h"
#include "record_head.h"
#include "node_json_file.h"
#include "host_path.h"
#include "spisor/file.h"

#if defined(_WIN32)
#include <process.h>
#define current_process_id() _getpid()
#else
#include <unistd.h>
#define current_process_id() getpid()
#endif

/** A stamp counts for three intervals, so for an hour, longer than one download may take. */
#define HOLD_MILLISECONDS 1200000.0

/** @implNote As long for every install of a process, so that each takes the same memory. */
char *runtime_hold_path(const char *state) {
    static volatile long hold_number = 0;
    char name[64];
    snprintf(name, sizeof name, "%d-%010ld" RUNTIME_JSON_EXTENSION, (int)current_process_id(),
             (long)runtime_atomic_increment(&hold_number));
    const char *segments[4] = {state, "bundles", "installs", name};
    return runtime_joined_segments(segments, 4);
}

/** What file holds: {format, pid, started?, aliveAt, checkMilliseconds, versions} as text; NULL when memory runs out. */
static char *hold_text(const cJSON *versions) {
    cJSON *hold = cJSON_CreateObject();
    double pid = (double)current_process_id();
    int built = hold != NULL && runtime_add_record_head(hold, pid, runtime_process_start(pid)) &&
                cJSON_AddNumberToObject(hold, "aliveAt", floor(runtime_now_milliseconds())) != NULL &&
                cJSON_AddNumberToObject(hold, "checkMilliseconds", HOLD_MILLISECONDS) != NULL &&
                runtime_add_owned(hold, "versions", cJSON_Duplicate(versions, 1));
    char *text = built ? cJSON_PrintUnformatted(hold) : NULL;
    cJSON_Delete(hold);
    return text;
}

spisor_status runtime_hold_versions(const char *file, const cJSON *versions) {
    char *folder = runtime_joined(file, "..");
    char *text = folder == NULL ? NULL : hold_text(versions);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    if (status == SPISOR_OK) {
        status = spisor_replace_file(file, (const uint8_t *)text, strlen(text));
    }
    cJSON_free(text);
    spisor_memory_release(folder);
    return status == SPISOR_OK || status == SPISOR_OUT_OF_MEMORY ? status : SPISOR_REFUSED;
}

/** Adds what the hold named name keeps, deleting one whose install is over but none of a newer version, which sets *has_newer; 0 when memory runs out. */
static int add_hold(cJSON *held, const char *state, const char *name, double now, int *has_newer) {
    const char *segments[4] = {state, "bundles", "installs", name};
    char *path = runtime_joined_segments(segments, 4);
    int out_of_memory = path == NULL;
    cJSON *hold = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    cJSON *versions = cJSON_DetachItemFromObjectCaseSensitive(hold, "versions");
    int added = !out_of_memory;
    if (added && runtime_is_newer_running(hold)) {
        *has_newer = 1;
    } else if (added && runtime_is_known_format(hold) && runtime_is_version_map(versions) &&
        runtime_is_stamp_fresh(runtime_number_or_nan(hold, "pid"), runtime_number_or_nan(hold, "aliveAt"),
                               runtime_number_or_nan(hold, "checkMilliseconds"), now)) {
        added = cJSON_AddItemToArray(held, versions);
        versions = added ? NULL : versions;
    } else if (added) {
        added = runtime_remove_file_entry(path) != RUNTIME_ENTRY_OUT_OF_MEMORY;
    }
    cJSON_Delete(versions);
    cJSON_Delete(hold);
    spisor_memory_release(path);
    return added;
}

cJSON *runtime_held_versions(const char *state, double now, int *has_newer) {
    *has_newer = 0;
    const char *segments[3] = {state, "bundles", "installs"};
    cJSON *names = runtime_cache_json_names(segments, 3);
    cJSON *held = names == NULL ? NULL : cJSON_CreateArray();
    const cJSON *name;
    cJSON_ArrayForEach(name, names) {
        if (held != NULL && !add_hold(held, state, name->valuestring, now, has_newer)) {
            cJSON_Delete(held);
            held = NULL;
        }
    }
    cJSON_Delete(names);
    return held;
}
