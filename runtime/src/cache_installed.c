#include "cache_installed.h"
#include "allocation.h"

#include <stdlib.h>
#include <string.h>

#include "cache_folders.h"
#include "cache_marker.h"
#include "identity.h"
#include "host_path.h"

typedef runtime_cache_presence (*version_test)(const char *directory);

static runtime_cache_presence is_marked(const char *cache, const char *root, const char *id, const char *version, const char *platform,
                     version_test test) {
    const char *segments[5] = {cache, root, id, version, platform};
    char *directory = runtime_joined_segments(segments, platform == NULL ? 4 : 5);
    runtime_cache_presence marked = directory == NULL ? RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY : test(directory);
    spisor_memory_release(directory);
    return marked;
}

/** The versions of id marked complete, or NULL when memory runs out. */
static cJSON *marked_versions(const char *cache, const char *root, const char *id, const char *platform,
                              version_test test) {
    const char *segments[3] = {cache, root, id};
    cJSON *versions = runtime_cache_folder_names(segments, 3);
    cJSON *version = versions == NULL ? NULL : versions->child;
    while (version != NULL) {
        cJSON *next = version->next;
        runtime_cache_presence marked = is_marked(cache, root, id, version->valuestring, platform, test);
        if (marked == RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY) {
            cJSON_Delete(versions);
            return NULL;
        }
        if (marked == RUNTIME_CACHE_NOT_PRESENT) {
            cJSON_Delete(cJSON_DetachItemViaPointer(versions, version));
        }
        version = next;
    }
    return versions;
}

/** Adds the versions of the item whose folder is given to installed, under its key, unless there are none; 0 when memory runs out. */
static int add_versions(cJSON *installed, const char *folder, cJSON *versions) {
    if (versions == NULL) {
        return 0;
    }
    if (cJSON_GetArraySize(versions) == 0) {
        cJSON_Delete(versions);
        return 1;
    }
    char *key = runtime_item_key_of_folder(folder);
    int added = key != NULL && cJSON_AddItemToObject(installed, key, versions);
    if (!added) {
        cJSON_Delete(versions);
    }
    spisor_memory_release(key);
    return added;
}

static cJSON *installed_under(const char *cache, const char *root, const char *platform, version_test test) {
    const char *segments[2] = {cache, root};
    cJSON *ids = runtime_cache_folder_names(segments, 2);
    cJSON *installed = ids == NULL ? NULL : cJSON_CreateObject();
    for (const cJSON *id = installed == NULL ? NULL : ids->child; id != NULL; id = id->next) {
        if (!add_versions(installed, id->valuestring, marked_versions(cache, root, id->valuestring, platform, test))) {
            cJSON_Delete(installed);
            installed = NULL;
            break;
        }
    }
    cJSON_Delete(ids);
    return installed;
}

cJSON *runtime_cache_installed_bundles(const char *cache) {
    return installed_under(cache, "bundles", NULL, runtime_cache_has_files);
}

cJSON *runtime_cache_installed_libraries(const char *cache, const char *platform) {
    return installed_under(cache, "libraries", platform, runtime_cache_has_files);
}

cJSON *runtime_cache_marked_bundles(const char *cache) {
    return installed_under(cache, "bundles", NULL, runtime_cache_has_marker);
}

cJSON *runtime_cache_marked_libraries(const char *cache, const char *platform) {
    return installed_under(cache, "libraries", platform, runtime_cache_has_marker);
}

static int compare_names(const void *left, const void *right) {
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

/** Every platform folder name under every library version, duplicates included; NULL when memory runs out. */
static cJSON *platform_folders(const char *cache) {
    const char *root[2] = {cache, "libraries"};
    cJSON *ids = runtime_cache_folder_names(root, 2);
    cJSON *found = ids == NULL ? NULL : cJSON_CreateArray();
    for (const cJSON *id = found == NULL ? NULL : ids->child; found != NULL && id != NULL; id = id->next) {
        const char *id_segments[3] = {cache, "libraries", id->valuestring};
        cJSON *versions = runtime_cache_folder_names(id_segments, 3);
        for (const cJSON *version = versions == NULL ? NULL : versions->child; version != NULL; version = version->next) {
            const char *version_segments[4] = {cache, "libraries", id->valuestring, version->valuestring};
            cJSON *platforms = runtime_cache_folder_names(version_segments, 4);
            while (platforms != NULL && platforms->child != NULL) {
                cJSON_AddItemToArray(found, cJSON_DetachItemViaPointer(platforms, platforms->child));
            }
            cJSON_Delete(platforms);
        }
        cJSON_Delete(versions);
    }
    cJSON_Delete(ids);
    return found;
}

cJSON *runtime_cache_library_platforms(const char *cache) {
    cJSON *found = platform_folders(cache);
    int count = found == NULL ? 0 : cJSON_GetArraySize(found);
    const char **names = count == 0 ? NULL : spisor_memory_allocate((size_t)count * sizeof *names);
    cJSON *platforms = found == NULL || (count > 0 && names == NULL) ? NULL : cJSON_CreateArray();
    int index = 0;
    for (const cJSON *name = platforms == NULL ? NULL : found->child; name != NULL; name = name->next) {
        names[index++] = name->valuestring;
    }
    if (platforms != NULL && count > 1) {
        qsort(names, (size_t)count, sizeof *names, compare_names);
    }
    for (index = 0; platforms != NULL && index < count; index++) {
        if (index == 0 || strcmp(names[index], names[index - 1]) != 0) {
            cJSON_AddItemToArray(platforms, cJSON_CreateString(names[index]));
        }
    }
    spisor_memory_release((void *)names);
    cJSON_Delete(found);
    return platforms;
}
