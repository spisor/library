#include "known_sizes.h"

#include <string.h>

#include "paths.h"
#include "spisor/allocation.h"
#include "spisor/file.h"
#include "spisor/json_file.h"
#include "spisor/path.h"

static char *path_of(const host_context *context, const char *loader_id, const char *name) {
    const char *segments[4] = {context->cache, "hosts", loader_id, name};
    return spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, name == NULL ? 3 : 4);
}

cJSON *host_known_sizes(const host_context *context, const char *loader_id) {
    char *path = path_of(context, loader_id, "sizes.json");
    spisor_json_file_state state = SPISOR_JSON_FILE_UNREADABLE;
    cJSON *known = path == NULL ? NULL : spisor_read_json_file(path, &state);
    spisor_memory_release(path);
    if (cJSON_IsObject(known)) {
        return known;
    }
    cJSON_Delete(known);
    return cJSON_CreateObject();
}

void host_keep_sizes(const host_context *context, const char *loader_id, const cJSON *known) {
    char *folder = path_of(context, loader_id, NULL);
    char *path = path_of(context, loader_id, "sizes.json");
    char *text = cJSON_PrintUnformatted(known);
    if (folder != NULL && path != NULL && text != NULL && spisor_make_directories(folder) == SPISOR_OK) {
        (void)spisor_replace_file(path, (const uint8_t *)text, strlen(text));
    }
    cJSON_free(text);
    spisor_memory_release(path);
    spisor_memory_release(folder);
}
