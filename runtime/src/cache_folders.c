#include "cache_folders.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "cache_place.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "paths.h"
#include "spisor/path.h"
#include "host_path.h"

/** The names, unless the folder could not be listed for want of memory, which drops them. */
static cJSON *listed_or_dropped(cJSON *names, spisor_status listed) {
    if (listed == SPISOR_OUT_OF_MEMORY) {
        cJSON_Delete(names);
        return NULL;
    }
    return names;
}

void runtime_cache_remove_empty_folders(const char *cache, const char *directory) {
    static const char *const above[] = {".."};
    char *root = runtime_cache_resolve(cache, NULL, 0);
    char *folder = runtime_cache_resolve(directory, NULL, 0);
    while (root != NULL && folder != NULL && runtime_cache_is_strictly_inside(root, folder) &&
           runtime_remove_empty_directory(folder) == RUNTIME_ENTRY_DONE) {
        char *parent = runtime_cache_resolve(folder, above, 1);
        spisor_memory_release(folder);
        folder = parent;
    }
    spisor_memory_release(folder);
    spisor_memory_release(root);
}

cJSON *runtime_cache_folder_names(const char *const *segments, size_t count) {
    char *path = runtime_joined_segments(segments, count);
    cJSON *names = path == NULL ? NULL : cJSON_CreateArray();
    spisor_directory_listing listing = {NULL, 0};
    spisor_status listed = names == NULL ? SPISOR_OUT_OF_MEMORY : spisor_list_directory(path, &listing);
    names = listed_or_dropped(names, listed);
    if (listed == SPISOR_OK) {
        for (size_t index = 0; names != NULL && index < listing.count; index++) {
            cJSON *name = listing.entries[index].is_directory ? cJSON_CreateString(listing.entries[index].name) : NULL;
            if (listing.entries[index].is_directory && (name == NULL || !cJSON_AddItemToArray(names, name))) {
                cJSON_Delete(name);
                cJSON_Delete(names);
                names = NULL;
            }
        }
        spisor_free_directory_listing(&listing);
    }
    spisor_memory_release(path);
    return names;
}

static int is_json_name(const char *name) {
    size_t length = strlen(name);
    return length >= strlen(RUNTIME_JSON_EXTENSION) &&
           strcmp(name + length - strlen(RUNTIME_JSON_EXTENSION), RUNTIME_JSON_EXTENSION) == 0;
}

cJSON *runtime_cache_json_names(const char *const *segments, size_t count) {
    char *folder = runtime_joined_segments(segments, count);
    cJSON *names = folder == NULL ? NULL : cJSON_CreateArray();
    spisor_directory_listing listing = {NULL, 0};
    spisor_status listed = names == NULL ? SPISOR_OUT_OF_MEMORY : spisor_list_directory(folder, &listing);
    names = listed_or_dropped(names, listed);
    if (listed == SPISOR_OK) {
        for (size_t index = 0; names != NULL && index < listing.count; index++) {
            const char *name = listing.entries[index].name;
            cJSON *entry = is_json_name(name) ? cJSON_CreateString(name) : NULL;
            if (is_json_name(name) && (entry == NULL || !cJSON_AddItemToArray(names, entry))) {
                cJSON_Delete(entry);
                cJSON_Delete(names);
                names = NULL;
            }
        }
        spisor_free_directory_listing(&listing);
    }
    spisor_memory_release(folder);
    return names;
}
