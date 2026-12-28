#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "cache_marker.h"
#include "allocation.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cache_place.h"
#include "refusal_json.h"
#include "text_builder.h"
#include "file_stream.h"
#include "environment_names.h"
#include "node_json_file.h"
#include "paths.h"
#include "sha256_file.h"
#include "spisor/file.h"
#include "spisor/json_write.h"
#include "spisor/path.h"

#define REINSTALL_FIX "install the version again; the cache refetches every file whose hash does not match"

typedef struct file_verdict {
    cJSON *damaged;
    int out_of_memory;
} file_verdict;

static char *named_path(const char *directory, const char *name) {
    const char *segments[2] = {directory, name};
    return spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 2);
}

static char *marker_path(const char *directory) {
    return named_path(directory, RUNTIME_INSTALL_MARKER);
}

static int is_sha256(const char *text) {
    size_t length = 0;
    for (; text[length] != 0; length++) {
        char digit = text[length];
        if (!((digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f'))) {
            return 0;
        }
    }
    return length == 64;
}

static int is_hash_map(const cJSON *files) {
    if (!cJSON_IsObject(files)) {
        return 0;
    }
    for (const cJSON *member = files->child; member != NULL; member = member->next) {
        if (!cJSON_IsString(member) || !is_sha256(member->valuestring)) {
            return 0;
        }
    }
    return 1;
}

/**
 * The marker's files member, detached, or NULL when the marker is missing or not a map of hashes, *out_of_memory set
 * when memory ran out reading it.
 */
static cJSON *recorded_hashes(const char *path, int *out_of_memory) {
    cJSON *marker = runtime_read_node_json(path, out_of_memory);
    cJSON *files = cJSON_IsObject(marker) ? cJSON_GetObjectItemCaseSensitive(marker, "files") : NULL;
    cJSON *hashes = is_hash_map(files) ? cJSON_DetachItemViaPointer(marker, files) : NULL;
    cJSON_Delete(marker);
    return hashes;
}

int runtime_cache_is_marker_key(const char *key) {
    return spisor_equal_ignoring_ascii_case(key, RUNTIME_INSTALL_MARKER) ||
           spisor_equal_ignoring_ascii_case(key, RUNTIME_BOOTED_MARKER);
}

static cJSON *hashes_named_by(const char *directory, const char *marker, int *out_of_memory) {
    char *path = named_path(directory, marker);
    cJSON *hashes = path == NULL ? NULL : recorded_hashes(path, out_of_memory);
    *out_of_memory = path == NULL || *out_of_memory;
    spisor_memory_release(path);
    return hashes;
}

cJSON *runtime_cache_marked_hashes(const char *directory, int *out_of_memory) {
    return hashes_named_by(directory, RUNTIME_INSTALL_MARKER, out_of_memory);
}

cJSON *runtime_cache_installed_hashes(const char *directory, int *out_of_memory) {
    cJSON *hashes = runtime_cache_marked_hashes(directory, out_of_memory);
    return hashes != NULL || *out_of_memory ? hashes
                                            : hashes_named_by(directory, RUNTIME_BOOTED_MARKER, out_of_memory);
}

/** Writes directory's marker with the bytes of the one from before, unless it has one; 0 when it has neither. */
static int copy_booted_marker(const char *directory, int *out_of_memory) {
    char *marker = named_path(directory, RUNTIME_INSTALL_MARKER);
    char *booted = named_path(directory, RUNTIME_BOOTED_MARKER);
    spisor_file_presence presence = marker == NULL || booted == NULL ? SPISOR_FILE_OUT_OF_MEMORY
                                                                     : spisor_probe_file(marker);
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *bytes = presence == SPISOR_FILE_MISSING ? spisor_read_file_reporting(booted, &length, &outcome) : NULL;
    spisor_status written = bytes == NULL ? SPISOR_REFUSED : spisor_replace_file(marker, bytes, length);
    *out_of_memory = presence == SPISOR_FILE_OUT_OF_MEMORY || outcome == SPISOR_READ_OUT_OF_MEMORY ||
                     written == SPISOR_OUT_OF_MEMORY;
    spisor_memory_release(bytes);
    spisor_memory_release(booted);
    spisor_memory_release(marker);
    return presence == SPISOR_FILE_PRESENT || written == SPISOR_OK;
}

int runtime_cache_take_over(const char *cache, const char *id, const char *version, int *out_of_memory) {
    *out_of_memory = 0;
    char *directory = runtime_cache_bundle_directory(cache, id, version, out_of_memory);
    int taken = directory != NULL && copy_booted_marker(directory, out_of_memory);
    spisor_memory_release(directory);
    return taken;
}

runtime_cache_presence runtime_cache_has_marker(const char *directory) {
    int out_of_memory = 0;
    cJSON *hashes = runtime_cache_marked_hashes(directory, &out_of_memory);
    runtime_cache_presence presence = out_of_memory     ? RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY
                                      : hashes != NULL ? RUNTIME_CACHE_PRESENT
                                                       : RUNTIME_CACHE_NOT_PRESENT;
    cJSON_Delete(hashes);
    return presence;
}

static runtime_cache_presence cache_presence_of(spisor_file_presence presence) {
    if (presence == SPISOR_FILE_OUT_OF_MEMORY) {
        return RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY;
    }
    return presence == SPISOR_FILE_PRESENT ? RUNTIME_CACHE_PRESENT : RUNTIME_CACHE_NOT_PRESENT;
}

static runtime_cache_presence names_present_files(const char *directory, const cJSON *hashes) {
    const char *none = NULL;
    char *resolved_directory = runtime_cache_resolve(directory, &none, 0);
    runtime_cache_presence presence =
        resolved_directory != NULL ? RUNTIME_CACHE_PRESENT : RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY;
    for (const cJSON *member = resolved_directory != NULL ? hashes->child : NULL;
         presence == RUNTIME_CACHE_PRESENT && member != NULL; member = member->next) {
        const char *key = member->string;
        char *path = runtime_cache_resolve(resolved_directory, &key, 1);
        if (path == NULL) {
            presence = RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY;
        } else if (!runtime_cache_is_strictly_inside(resolved_directory, path)) {
            presence = RUNTIME_CACHE_NOT_PRESENT;
        } else {
            presence = cache_presence_of(spisor_probe_file(path));
        }
        spisor_memory_release(path);
    }
    spisor_memory_release(resolved_directory);
    return presence;
}

runtime_cache_presence runtime_cache_has_files(const char *directory) {
    int out_of_memory = 0;
    cJSON *hashes = runtime_cache_marked_hashes(directory, &out_of_memory);
    runtime_cache_presence presence = out_of_memory ? RUNTIME_CACHE_PRESENCE_OUT_OF_MEMORY
                                      : hashes == NULL
                                          ? RUNTIME_CACHE_NOT_PRESENT
                                          : names_present_files(directory, hashes);
    cJSON_Delete(hashes);
    return presence;
}

static int add_copy(cJSON *marker, const char *name, const cJSON *value) {
    cJSON *copy = cJSON_Duplicate(value, 1);
    if (copy == NULL || !cJSON_AddItemToObject(marker, name, copy)) {
        cJSON_Delete(copy);
        return 0;
    }
    return 1;
}

static char *marker_text(const cJSON *hashes, const cJSON *sizes) {
    cJSON *marker = cJSON_CreateObject();
    if (marker == NULL || !add_copy(marker, "files", hashes) || !add_copy(marker, "sizes", sizes)) {
        cJSON_Delete(marker);
        return NULL;
    }
    char *pretty = spisor_json_stringify_pretty(marker);
    cJSON_Delete(marker);
    if (pretty == NULL) {
        return NULL;
    }
    spisor_text text;
    spisor_text_start(&text);
    spisor_text_add(&text, pretty);
    spisor_text_add_character(&text, '\n');
    spisor_memory_release(pretty);
    return spisor_text_finish(&text);
}

/** Whether the file at path holds text: SPISOR_OK when it does, SPISOR_REFUSED when not, or SPISOR_OUT_OF_MEMORY. */
static spisor_status holds_text(const char *path, const char *text) {
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    uint8_t *present = spisor_read_file_reporting(path, &length, &outcome);
    int same = present != NULL && length == strlen(text) && memcmp(present, text, length) == 0;
    spisor_memory_release(present);
    if (outcome == SPISOR_READ_OUT_OF_MEMORY) {
        return SPISOR_OUT_OF_MEMORY;
    }
    return same ? SPISOR_OK : SPISOR_REFUSED;
}

static spisor_status write_named(const char *directory, const char *name, const cJSON *hashes, const cJSON *sizes) {
    char *path = named_path(directory, name);
    char *text = path == NULL ? NULL : marker_text(hashes, sizes);
    spisor_status status = SPISOR_OUT_OF_MEMORY;
    if (text != NULL) {
        status = spisor_replace_file(path, (const uint8_t *)text, strlen(text));
        status = status == SPISOR_REFUSED ? holds_text(path, text) : status;
    }
    spisor_memory_release(text);
    spisor_memory_release(path);
    return status;
}

spisor_status runtime_cache_write_marker(const char *directory, const cJSON *hashes, const cJSON *sizes) {
    return write_named(directory, RUNTIME_INSTALL_MARKER, hashes, sizes);
}

spisor_status runtime_cache_write_booted_marker(const char *directory, const cJSON *hashes, const cJSON *sizes) {
    return write_named(directory, RUNTIME_BOOTED_MARKER, hashes, sizes);
}

static cJSON *kind_only(const char *kind) {
    cJSON *answer = cJSON_CreateObject();
    if (answer != NULL && cJSON_AddStringToObject(answer, "kind", kind) == NULL) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

/** The damaged answer, taking detail, which it frees; NULL when memory runs out. */
static cJSON *damaged(char *detail, const char *file) {
    cJSON *answer = detail == NULL ? NULL : kind_only("damaged");
    int built = answer != NULL && cJSON_AddStringToObject(answer, "detail", detail) != NULL &&
                cJSON_AddStringToObject(answer, "fix", REINSTALL_FIX) != NULL &&
                (file == NULL || cJSON_AddStringToObject(answer, "file", file) != NULL);
    spisor_memory_release(detail);
    if (!built) {
        cJSON_Delete(answer);
        return NULL;
    }
    return answer;
}

static file_verdict verdict_of(cJSON *damaged_answer) {
    file_verdict verdict = {damaged_answer, damaged_answer == NULL};
    return verdict;
}

static file_verdict outside_verdict(const char *directory, const char *key) {
    const char *parts[4] = {"the completion marker names ", key, ", which is not a file of ", directory};
    return verdict_of(damaged(spisor_joined_text(parts, 4), key));
}

static file_verdict missing_verdict(const char *directory, const char *key) {
    const char *parts[5] = {"file ", key, " of ", directory, " is missing"};
    return verdict_of(damaged(spisor_joined_text(parts, 5), key));
}

static file_verdict changed_verdict(const char *directory, const char *key, const char *actual, const char *recorded) {
    const char *parts[8] = {"file ", key, " of ", directory, " has SHA-256 ", actual, ", but its install recorded ",
                            recorded};
    return verdict_of(damaged(spisor_joined_text(parts, 8), key));
}

static file_verdict check_file(const char *directory, const char *resolved_directory, const cJSON *recorded,
                               const runtime_work_end *until) {
    const char *key = recorded->string;
    char *path = runtime_cache_resolve(resolved_directory, &key, 1);
    file_verdict verdict = {NULL, path == NULL};
    char actual[DOWNLOAD_SHA256_HEX_SIZE];
    if (path == NULL) {
        return verdict;
    }
    spisor_status hashed = SPISOR_REFUSED;
    uint64_t size = 0;
    if (runtime_cache_is_marker_key(key) || !runtime_cache_is_strictly_inside(resolved_directory, path)) {
        verdict = outside_verdict(directory, key);
    } else if ((hashed = runtime_sha256_file_until(path, until, actual, &size)) == SPISOR_OUT_OF_MEMORY) {
        verdict.out_of_memory = 1;
    } else if (hashed == SPISOR_NONE) {
        verdict = verdict_of(kind_only("unread"));
    } else if (hashed != SPISOR_OK) {
        verdict = missing_verdict(directory, key);
    } else if (strcmp(actual, recorded->valuestring) != 0) {
        verdict = changed_verdict(directory, key, actual, recorded->valuestring);
    }
    spisor_memory_release(path);
    return verdict;
}

static cJSON *check_recorded(const char *directory, const cJSON *hashes, const runtime_work_end *until) {
    const char *none = NULL;
    char *resolved_directory = runtime_cache_resolve(directory, &none, 0);
    size_t count = 0;
    const cJSON **members = resolved_directory == NULL ? NULL : spisor_json_members_in_javascript_order(hashes, &count);
    cJSON *answer = NULL;
    if (resolved_directory != NULL && (members != NULL || count == 0)) {
        file_verdict verdict = {NULL, 0};
        for (size_t index = 0; index < count && verdict.damaged == NULL && !verdict.out_of_memory; index++) {
            verdict = check_file(directory, resolved_directory, members[index], until);
        }
        answer = verdict.out_of_memory ? NULL : verdict.damaged != NULL ? verdict.damaged : kind_only("intact");
    }
    spisor_memory_release((void *)members);
    spisor_memory_release(resolved_directory);
    return answer;
}

cJSON *runtime_cache_check_version_until(const char *directory, const runtime_work_end *until) {
    char *path = marker_path(directory);
    spisor_file_presence presence = path == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(path);
    if (presence != SPISOR_FILE_PRESENT) {
        spisor_memory_release(path);
        return presence == SPISOR_FILE_OUT_OF_MEMORY ? NULL : kind_only("absent");
    }
    int out_of_memory = 0;
    cJSON *hashes = recorded_hashes(path, &out_of_memory);
    cJSON *answer;
    if (out_of_memory) {
        answer = NULL;
    } else if (hashes == NULL) {
        const char *parts[3] = {"the completion marker ", path, " is not readable"};
        answer = damaged(spisor_joined_text(parts, 3), NULL);
    } else {
        answer = check_recorded(directory, hashes, until);
    }
    cJSON_Delete(hashes);
    spisor_memory_release(path);
    return answer;
}

cJSON *runtime_cache_check_version(const char *directory) {
    return runtime_cache_check_version_until(directory, NULL);
}

/** The size of the file at path in bytes in *size: SPISOR_REFUSED when it cannot be opened or measured. */
static spisor_status file_size(const char *path, double *size) {
    int out_of_memory;
    FILE *file = runtime_open_file(path, RUNTIME_FILE_READ, &out_of_memory);
    if (file == NULL) {
        return out_of_memory ? SPISOR_OUT_OF_MEMORY : SPISOR_REFUSED;
    }
#if defined(_WIN32)
    long long end = _fseeki64(file, 0, SEEK_END) == 0 ? _ftelli64(file) : -1;
#else
    long long end = fseeko(file, 0, SEEK_END) == 0 ? (long long)ftello(file) : -1;
#endif
    fclose(file);
    *size = (double)end;
    return end >= 0 ? SPISOR_OK : SPISOR_REFUSED;
}

static file_verdict unsized_verdict(const char *directory, const char *key) {
    const char *parts[4] = {"the completion marker of ", directory, " records no size for ", key};
    return verdict_of(damaged(spisor_joined_text(parts, 4), key));
}

static file_verdict resized_verdict(const char *directory, const char *key, double actual, double recorded) {
    char actual_text[32];
    char recorded_text[32];
    snprintf(actual_text, sizeof actual_text, "%.0f", actual);
    snprintf(recorded_text, sizeof recorded_text, "%.0f", recorded);
    const char *parts[8] = {"file ", key, " of ", directory, " has ", actual_text, " bytes, but its install recorded ",
                            recorded_text};
    return verdict_of(damaged(spisor_joined_text(parts, 8), key));
}

static file_verdict check_size(const char *directory, const char *resolved_directory, const char *key, const cJSON *sizes) {
    const cJSON *recorded = cJSON_GetObjectItemCaseSensitive(sizes, key);
    if (!cJSON_IsNumber(recorded)) {
        return unsized_verdict(directory, key);
    }
    char *path = runtime_cache_resolve(resolved_directory, &key, 1);
    file_verdict verdict = {NULL, path == NULL};
    double actual = 0;
    if (path == NULL) {
        return verdict;
    }
    spisor_status measured = SPISOR_REFUSED;
    if (runtime_cache_is_marker_key(key) || !runtime_cache_is_strictly_inside(resolved_directory, path)) {
        verdict = outside_verdict(directory, key);
    } else if ((measured = file_size(path, &actual)) == SPISOR_OUT_OF_MEMORY) {
        verdict.out_of_memory = 1;
    } else if (measured != SPISOR_OK) {
        verdict = missing_verdict(directory, key);
    } else if (actual != recorded->valuedouble) {
        verdict = resized_verdict(directory, key, actual, recorded->valuedouble);
    }
    spisor_memory_release(path);
    return verdict;
}

static cJSON *check_sizes(const char *directory, const cJSON *hashes, const cJSON *sizes) {
    const char *none = NULL;
    char *resolved_directory = runtime_cache_resolve(directory, &none, 0);
    file_verdict verdict = {NULL, resolved_directory == NULL};
    for (const cJSON *member = resolved_directory == NULL ? NULL : hashes->child;
         member != NULL && verdict.damaged == NULL && !verdict.out_of_memory; member = member->next) {
        verdict = check_size(directory, resolved_directory, member->string, sizes);
    }
    spisor_memory_release(resolved_directory);
    return verdict.out_of_memory ? NULL : verdict.damaged != NULL ? verdict.damaged : kind_only("intact");
}

cJSON *runtime_cache_check_version_sizes(const char *directory) {
    char *path = marker_path(directory);
    spisor_file_presence presence = path == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(path);
    if (presence != SPISOR_FILE_PRESENT) {
        spisor_memory_release(path);
        return presence == SPISOR_FILE_OUT_OF_MEMORY ? NULL : kind_only("absent");
    }
    int out_of_memory;
    cJSON *marker = runtime_read_node_json(path, &out_of_memory);
    const cJSON *files = cJSON_IsObject(marker) ? cJSON_GetObjectItemCaseSensitive(marker, "files") : NULL;
    cJSON *answer;
    if (out_of_memory) {
        answer = NULL;
    } else if (!is_hash_map(files)) {
        const char *parts[3] = {"the completion marker ", path, " is not readable"};
        answer = damaged(spisor_joined_text(parts, 3), NULL);
    } else {
        answer = check_sizes(directory, files, cJSON_GetObjectItemCaseSensitive(marker, "sizes"));
    }
    cJSON_Delete(marker);
    spisor_memory_release(path);
    return answer;
}
