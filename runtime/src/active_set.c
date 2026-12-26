#include "active_set.h"

#include <stdlib.h>
#include <string.h>

#include "active_set_shape.h"
#include "allocation.h"
#include "cache_marker.h"
#include "cache_place.h"
#include "refusal_json.h"
#include "download/sha256.h"
#include "host_advice.h"
#include "host_path.h"
#include "install_run.h"
#include "json_members.h"
#include "json_service.h"
#include "kept_format.h"
#include "node_json_file.h"
#include "spisor/file.h"
#include "spisor/json_write.h"

#define NOT_INSTALLED_FIX "hand over the portable, state and cache folders of the install that holds it"

static const cJSON *item_of(const cJSON *set, const char *id) {
    return cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(set, "items"), id);
}

char *runtime_active_set_path(const char *cache) {
    const char *segments[3] = {cache, "hosts", RUNTIME_ECOSYSTEM_HOST_ID ".json"};
    return runtime_joined_segments(segments, 3);
}

static runtime_set_presence presence_without(const char *path) {
    spisor_file_presence presence = spisor_probe_file(path);
    return presence == SPISOR_FILE_OUT_OF_MEMORY ? RUNTIME_SET_OUT_OF_MEMORY
           : presence == SPISOR_FILE_PRESENT     ? RUNTIME_SET_UNREADABLE
                                                 : RUNTIME_SET_ABSENT;
}

runtime_set_presence runtime_open_active_set(const char *cache, cJSON **set) {
    char *path = runtime_active_set_path(cache);
    int out_of_memory = path == NULL;
    *set = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    int is_newer = *set != NULL && !runtime_is_known_format(*set);
    if (*set != NULL && (is_newer || !runtime_is_active_set(*set))) {
        cJSON_Delete(*set);
        *set = NULL;
    }
    runtime_set_presence presence = out_of_memory  ? RUNTIME_SET_OUT_OF_MEMORY
                                    : is_newer     ? RUNTIME_SET_OTHER_FORMAT
                                    : *set != NULL ? RUNTIME_SET_READ
                                                   : presence_without(path);
    spisor_memory_release(path);
    return presence;
}

cJSON *runtime_read_active_set(const char *cache, int *out_of_memory) {
    cJSON *set = NULL;
    *out_of_memory = runtime_open_active_set(cache, &set) == RUNTIME_SET_OUT_OF_MEMORY;
    return set;
}

static void keep_booted_members(cJSON *set) {
    cJSON *member = set->child;
    while (member != NULL) {
        cJSON *next = member->next;
        if (strcmp(member->string, "libraries") != 0 && strcmp(member->string, "host") != 0) {
            cJSON_Delete(cJSON_DetachItemViaPointer(set, member));
        }
        member = next;
    }
}

cJSON *runtime_read_booted_set(const char *cache, int *out_of_memory) {
    char *path = runtime_active_set_path(cache);
    *out_of_memory = path == NULL;
    cJSON *set = path == NULL ? NULL : runtime_read_node_json(path, out_of_memory);
    if (cJSON_IsObject(set) && !runtime_is_known_format(set)) {
        keep_booted_members(set);
    }
    if (set != NULL && !runtime_is_active_set(set)) {
        cJSON_Delete(set);
        set = NULL;
    }
    spisor_memory_release(path);
    return set;
}

cJSON *runtime_set_refusal(const char *cache, runtime_set_presence presence) {
    if (presence != RUNTIME_SET_UNREADABLE && presence != RUNTIME_SET_OTHER_FORMAT) {
        return NULL;
    }
    int is_newer = presence == RUNTIME_SET_OTHER_FORMAT;
    char *path = runtime_active_set_path(cache);
    const char *parts[2] = {path, is_newer ? ", which records what is in use, was written by a newer version"
                                           : ", which records what is in use, cannot be read"};
    cJSON *refusal =
        path == NULL ? NULL : spisor_refusal_json(parts, 2, is_newer ? RUNTIME_NEWER_FORMAT_FIX : RUNTIME_MEND_FIX);
    spisor_memory_release(path);
    return refusal;
}

int runtime_is_set_usable(const char *cache, cJSON **refusal) {
    cJSON *set = NULL;
    runtime_set_presence presence = runtime_open_active_set(cache, &set);
    cJSON_Delete(set);
    *refusal = runtime_set_refusal(cache, presence);
    return presence == RUNTIME_SET_READ || presence == RUNTIME_SET_ABSENT;
}

spisor_status runtime_keep_unreadable_set(const char *cache) {
    char *path = runtime_active_set_path(cache);
    const char *parts[2] = {path, ".unreadable"};
    char *copy = path == NULL ? NULL : spisor_joined_text(parts, 2);
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_OUT_OF_MEMORY;
    uint8_t *bytes = copy == NULL ? NULL : spisor_read_file_reporting(path, &length, &outcome);
    spisor_status kept = bytes != NULL                          ? spisor_replace_file(copy, bytes, length)
                         : outcome == SPISOR_READ_OUT_OF_MEMORY ? SPISOR_OUT_OF_MEMORY
                                                                : SPISOR_REFUSED;
    spisor_memory_release(bytes);
    spisor_memory_release(copy);
    spisor_memory_release(path);
    return kept;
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
    char *text = pretty == NULL ? NULL : spisor_joined_text(line, 2);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY : write_text(cache, path, text);
    const char *parts[2] = {path, ", which records what is in use, could not be written"};
    *problem = status == SPISOR_OK || status == SPISOR_OUT_OF_MEMORY ? NULL : spisor_joined_text(parts, 2);
    spisor_memory_release(text);
    spisor_memory_release(pretty);
    spisor_memory_release(path);
    return status == SPISOR_OK;
}

const char *runtime_active_version(const cJSON *set, const char *id) {
    return runtime_json_text(item_of(set, id), "version");
}

int runtime_is_version_in_use(const char *cache, const char *id, const char *version, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    const char *active = runtime_active_version(set, id);
    int is_in_use = active != NULL && strcmp(active, version) == 0;
    const char *parts[4] = {"no install in ", cache, " holds ", id};
    if (!out_of_memory && active == NULL) {
        *refusal = spisor_refusal_json(parts, 4, NOT_INSTALLED_FIX);
    } else if (!out_of_memory && !is_in_use) {
        *refusal = runtime_refusal("an update replaced the installed versions while this start began",
                                   "start it again");
    }
    cJSON_Delete(set);
    return is_in_use;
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
    char *content = hashes == NULL ? NULL : runtime_content_of_hashes(hashes);
    *out_of_memory = *out_of_memory || (hashes != NULL && content == NULL);
    cJSON_Delete(hashes);
    return content;
}

char *runtime_content_of_hashes(const cJSON *hashes) {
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
    char *content = members == NULL ? NULL : spisor_joined_text(parts, 1);
    spisor_memory_release((void *)members);
    return content;
}

/** Puts {version, content} for id into set's items; 0 when memory runs out. */
static int put_item(cJSON *set, const char *id, const char *version, const char *content) {
    cJSON *items = cJSON_GetObjectItemCaseSensitive(set, "items");
    items = items != NULL ? items : cJSON_AddObjectToObject(set, "items");
    cJSON *item = items == NULL ? NULL : cJSON_CreateObject();
    int built = item != NULL && cJSON_AddStringToObject(item, "version", version) != NULL &&
                cJSON_AddStringToObject(item, "content", content) != NULL;
    if (!built) {
        cJSON_Delete(item);
        return 0;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(items, id);
    return runtime_add_owned(items, id, item);
}

/** The content of cache/libraries/<id>/<version>/<platform>, as runtime_content_of. */
static char *library_content(const char *cache, const char *id, const char *version, const char *platform,
                             int *out_of_memory) {
    const char *segments[5] = {cache, "libraries", id, version, platform};
    char *directory = runtime_joined_segments(segments, 5);
    char *content = directory == NULL ? NULL : runtime_content_of(directory, out_of_memory);
    *out_of_memory = *out_of_memory || directory == NULL;
    spisor_memory_release(directory);
    return content;
}

/** The content of id at version, a bundle or, with platform not NULL, a library; NULL when neither is installed. */
static char *installed_content(const char *cache, const char *id, const char *version, const char *platform,
                               int *out_of_memory) {
    *out_of_memory = 0;
    char *directory = runtime_cache_bundle_directory(cache, id, version, out_of_memory);
    if (directory == NULL) {
        return NULL;
    }
    char *content = runtime_content_of(directory, out_of_memory);
    spisor_memory_release(directory);
    return content != NULL || *out_of_memory || platform == NULL
               ? content
               : library_content(cache, id, version, platform, out_of_memory);
}

int runtime_put_active_item(cJSON *set, const char *cache, const char *id, const char *version, const char *platform,
                            int *out_of_memory) {
    char *content = installed_content(cache, id, version, platform, out_of_memory);
    int put = content != NULL && put_item(set, id, version, content);
    *out_of_memory = *out_of_memory || (content != NULL && !put);
    spisor_memory_release(content);
    return put;
}

int runtime_put_active_bundle(cJSON *set, const char *cache, const char *id, const char *version, int *out_of_memory) {
    return runtime_put_active_item(set, cache, id, version, NULL, out_of_memory);
}

spisor_status runtime_activate_bundle(const char *cache, const char *id, const char *version) {
    int out_of_memory = 0;
    char *problem = NULL;
    cJSON *set = runtime_read_active_set(cache, &out_of_memory);
    if (set == NULL) {
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_OK;
    }
    spisor_status status = SPISOR_OK;
    if (!runtime_put_active_bundle(set, cache, id, version, &out_of_memory)) {
        status = out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    } else if (!runtime_replace_active_set(cache, set, &problem)) {
        status = problem == NULL ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    }
    spisor_memory_release(problem);
    cJSON_Delete(set);
    return status;
}

int runtime_holds_active_item(const char *cache, const cJSON *set, const char *id, const char *platform,
                              int *out_of_memory) {
    const char *version = runtime_active_version(set, id);
    const char *recorded = runtime_json_text(item_of(set, id), "content");
    *out_of_memory = 0;
    char *content = version == NULL ? NULL : installed_content(cache, id, version, platform, out_of_memory);
    int held = content != NULL && recorded != NULL && strcmp(content, recorded) == 0;
    spisor_memory_release(content);
    return held;
}

int runtime_holds_active_bundle(const char *cache, const cJSON *set, const char *id, int *out_of_memory) {
    return runtime_holds_active_item(cache, set, id, NULL, out_of_memory);
}
