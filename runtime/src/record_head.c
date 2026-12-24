#include "record_head.h"

#include <math.h>
#include <string.h>

#include "alive_stamp.h"
#include "allocation.h"
#include "cache_folders.h"
#include "cache_refusal.h"
#include "holders.h"
#include "host_path.h"
#include "json_members.h"
#include "kept_format.h"
#include "node_json_file.h"
#include "process_alive.h"

#define NEWER_SESSION_FIX "close its windows, or update, then try again; nothing was changed"

int runtime_add_record_head(cJSON *record, double pid, double started) {
    int added = cJSON_AddNumberToObject(record, "format", RUNTIME_KEPT_FORMAT) != NULL &&
                (isnan(pid) ? cJSON_AddNullToObject(record, "pid") : cJSON_AddNumberToObject(record, "pid", pid)) != NULL;
    return added && (!(started > 0) || cJSON_AddNumberToObject(record, "started", started) != NULL);
}

int runtime_is_newer_running(const cJSON *record) {
    double pid = runtime_number_or_nan(record, "pid");
    double started = runtime_number_or_nan(record, "started");
    return !runtime_is_known_format(record) && !isnan(pid) && runtime_may_be_process(pid, isnan(started) ? 0 : started);
}

cJSON *runtime_record_head_of(const cJSON *record) {
    static const char *const MEMBERS[] = {"format", "pid", "started"};
    cJSON *head = cJSON_CreateObject();
    for (size_t index = 0; head != NULL && index < sizeof MEMBERS / sizeof MEMBERS[0]; index++) {
        const cJSON *member = cJSON_GetObjectItemCaseSensitive(record, MEMBERS[index]);
        if (member != NULL && !cJSON_AddItemToObject(head, MEMBERS[index], cJSON_Duplicate(member, 1))) {
            cJSON_Delete(head);
            head = NULL;
        }
    }
    return head;
}

/**
 * Whether the file named name is a record of a layer of host_id: `<host_id>.json`, or `<host_id>.<language>.json`, each also
 * with `.ready` before its ending. An id may hold dots, so one that begins with another and a dot is none of the other's.
 */
static int is_record_of(const char *name, const char *host_id) {
    size_t length = strlen(host_id);
    if (strncmp(name, host_id, length) != 0 || name[length] != '.') {
        return 0;
    }
    const char *dot = strchr(name + length + 1, '.');
    return dot == NULL || strcmp(dot, RUNTIME_JSON_EXTENSION) == 0 || strcmp(dot, ".ready" RUNTIME_JSON_EXTENSION) == 0;
}

static int is_newer_record_at(const char *folder, const char *name, int *out_of_memory) {
    char *path = runtime_joined(folder, name);
    cJSON *record = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    int is_newer = runtime_is_newer_running(record);
    *out_of_memory = *out_of_memory || path == NULL;
    cJSON_Delete(record);
    spisor_memory_release(path);
    return is_newer;
}

cJSON *runtime_newer_session_refusal(const char *host_id) {
    const char *parts[3] = {"a newer version of ", host_id, " is running, whose session this one does not understand"};
    return runtime_cache_refusal(parts, 3, NEWER_SESSION_FIX);
}

int runtime_is_newer_session_running(const char *state, const char *host_id, cJSON **refusal) {
    const char *segments[2] = {state, RUNTIME_PROCESSES_FOLDER};
    char *folder = runtime_joined_segments(segments, 2);
    cJSON *names = folder == NULL ? NULL : runtime_cache_json_names(segments, 2);
    int out_of_memory = names == NULL;
    int is_newer = 0;
    const cJSON *name;
    *refusal = NULL;
    cJSON_ArrayForEach(name, names) {
        is_newer = is_newer || (!out_of_memory && is_record_of(name->valuestring, host_id) &&
                                is_newer_record_at(folder, name->valuestring, &out_of_memory));
    }
    cJSON_Delete(names);
    spisor_memory_release(folder);
    *refusal = is_newer ? runtime_newer_session_refusal(host_id) : NULL;
    return out_of_memory || (is_newer && *refusal == NULL) ? -1 : is_newer;
}
