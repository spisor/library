#include "kept_file.h"

#include "cache_refusal.h"
#include "node_json_file.h"
#include "record_head.h"

cJSON *runtime_newer_file_refusal(const char *what, const char *path) {
    const char *parts[4] = {what, " at ", path, " was written by a newer version"};
    return runtime_cache_refusal(parts, 4, RUNTIME_NEWER_FORMAT_FIX);
}

int runtime_is_newer_file(const char *path, const char *what, cJSON **refusal) {
    int out_of_memory = 0;
    cJSON *file = runtime_read_node_json(path, &out_of_memory);
    int is_newer = !out_of_memory && runtime_is_newer_running(file);
    *refusal = is_newer ? runtime_newer_file_refusal(what, path) : NULL;
    cJSON_Delete(file);
    return out_of_memory || is_newer;
}
