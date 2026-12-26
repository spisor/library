#ifndef RUNTIME_CACHE_FOLDERS_H
#define RUNTIME_CACHE_FOLDERS_H

#include "cJSON.h"

/**
 * The names of the real directories directly inside the path joined from segments, sorted, as an array
 * of strings; empty when it cannot be read, NULL when memory runs out. A link is never listed.
 */
cJSON *runtime_cache_folder_names(const char *const *segments, size_t count);

/**
 * Removes directory when it is empty or gone, then each folder above it that this leaves empty, up to cache, which stays.
 * What cannot be removed, or asked about when memory runs out, stays.
 */
void runtime_cache_remove_empty_folders(const char *cache, const char *directory);

#define RUNTIME_JSON_EXTENSION ".json"

/**
 * The names of the entries directly inside the path joined from segments that end in .json, sorted, as
 * an array of strings; empty when it cannot be read, NULL when memory runs out.
 */
cJSON *runtime_cache_json_names(const char *const *segments, size_t count);

#endif
