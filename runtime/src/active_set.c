#include "active_set.h"

#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "cache_marker.h"
#include "cache_place.h"
#include "cache_refusal.h"
#include "download/sha256.h"
#include "host_path.h"
#include "install_run.h"
#include "json_members.h"
#include "node_json_file.h"
#include "spisor/file.h"
#include "spisor/json_write.h"

static const cJSON *item_of(const cJSON *set, const char *id) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(set, "items"), id);
}

char *runtime_active_set_path(const char *cache) {
    const char *segments[3] = {cache, "hosts", RUNTIME_ECOSYSTEM_HOST_ID ".json"};
    return runtime_joined_segments(segments, 3);
}

cJSON *runtime_read_active_set(const char *cache, int *out_of_memory) {
    char *path = runtime_active_set_path(cache);
    *out_of_memory = path == NULL;
    cJSON *set = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    spisor_memory_release(path);
    if (set != NULL && !cJSON_IsObject(set)) {
        cJSON_Delete(set);
        set = NULL;
    }
    return set;
}

static spisor_status write_text(const char *cache, const char *path, const char *text) {
    const char *segments[2] = {cache, "hosts"};
    char *folder = runtime_joined_segments(segments, 2);
    spisor_status status = folder == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    spisor_memory_release(folder);
    return status == SPISOR_OK ? spisor_replace_file(path, (const uint8_t *)text, strlen(text)) : status;
}

int runtime_replace_active_set(const char *cache, const cJSON *set, char **problem) {
    char *path = runtime_active_set_path(cache);
    char *pretty = path == NULL ? NULL : spisor_json_stringify_pretty(set);
    const char *line[2] = {pretty, "\n"};
    char *text = pretty == NULL ? NULL : runtime_cache_text(line, 2);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY : write_text(cache, path, text);
    const char *parts[2] = {path, ", which records what is in use, could not be written"};
    *problem = status == SPISOR_OK || status == SPISOR_OUT_OF_MEMORY ? NULL : runtime_cache_text(parts, 2);
    spisor_memory_release(text);
    spisor_memory_release(pretty);
    spisor_memory_release(path);
    return status == SPISOR_OK;
}

const char *runtime_active_version(const cJSON *set, const char *id) {
    return runtime_json_text(item_of(set, id), "version");
}

static int by_name(const void *left, const void *right) {
    return strcmp((*(const cJSON *const *)left)->string, (*(const cJSON *const *)right)->string);
}

/** The members of hashes in the order of their names, as two catalogs may list the same files in another one; freed. */
static const cJSON **sorted_members(const cJSON *hashes, size_t *count) {
    *count = (size_t)cJSON_GetArraySize(hashes);
    const cJSON **members = spisor_memory_allocate((*count + 1) * sizeof *members);
    size_t index = 0;
    for (const cJSON *member = members == NULL ? NULL : hashes->child; member != NULL; member = member->next) {
        members[index++] = member;
    }
    if (members != NULL) {
        qsort(members, *count, sizeof *members, by_name);
    }
    return members;
}

char *runtime_content_of(const char *directory, int *out_of_memory) {
    cJSON *hashes = runtime_cache_marked_hashes(directory, out_of_memory);
    if (hashes == NULL) {
        return NULL;
    }
    size_t count = 0;
    const cJSON **members = sorted_members(hashes, &count);
    download_sha256 hash;
    char hex[DOWNLOAD_SHA256_HEX_SIZE];
    download_sha256_start(&hash);
    for (size_t index = 0; members != NULL && index < count; index++) {
        download_sha256_add(&hash, (const uint8_t *)members[index]->string, strlen(members[index]->string) + 1);
        download_sha256_add(&hash, (const uint8_t *)members[index]->valuestring, strlen(members[index]->valuestring) + 1);
    }
    download_sha256_hex(&hash, hex);
    const char *parts[1] = {hex};
    char *content = members == NULL ? NULL : runtime_cache_text(parts, 1);
    *out_of_memory = content == NULL;
    spisor_memory_release((void *)members);
    cJSON_Delete(hashes);
    return content;
}

int runtime_holds_active_bundle(const char *cache, const cJSON *set, const char *id, int *out_of_memory) {
    const char *version = runtime_active_version(set, id);
    const char *recorded = runtime_json_text(item_of(set, id), "content");
    char *directory = version == NULL ? NULL : runtime_cache_bundle_directory(cache, id, version, out_of_memory);
    int out_of_memory_reading = 0;
    char *content = directory == NULL ? NULL : runtime_content_of(directory, &out_of_memory_reading);
    int held = content != NULL && recorded != NULL && strcmp(content, recorded) == 0;
    *out_of_memory = *out_of_memory || out_of_memory_reading;
    spisor_memory_release(content);
    spisor_memory_release(directory);
    return held;
}
