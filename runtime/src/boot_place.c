#include "boot.h"

#include <string.h>

#include "allocation.h"
#include "boot_resolve.h"
#include "boot_stub.h"
#include "cache_marker.h"
#include "download/sha256.h"
#include "host_path.h"
#include "install_run.h"
#include "paths.h"
#include "platform_key.h"
#include "refusal_json.h"
#include "runnable.h"
#include "set_aside.h"
#include "spisor/file.h"

#define PLACEMENT_FIX "make sure that this file and its folder can be written, then install again"

/** One spisor-boot read whole, its bytes freed by who read it. */
typedef struct starter_program {
    uint8_t *bytes;
    size_t length;
} starter_program;

static int has_hash(const starter_program *program, const char *sha256) {
    download_sha256 hash;
    char actual[DOWNLOAD_SHA256_HEX_SIZE];
    download_sha256_start(&hash);
    download_sha256_add(&hash, program->bytes, program->length);
    download_sha256_hex(&hash, actual);
    return strcmp(actual, sha256) == 0;
}

/** Reads the program at path into *program, which holds none when it cannot be read; 0 when memory runs out. */
static int read_program(const char *path, starter_program *program) {
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    program->length = 0;
    program->bytes = spisor_read_file_reporting(path, &program->length, &outcome);
    return outcome != SPISOR_READ_OUT_OF_MEMORY;
}

static cJSON *changed_refusal(const char *path) {
    const char *parts[2] = {path, " is gone or changed since it was stored"};
    return spisor_refusal_json(parts, 2, "install again");
}

/** Reads the program stored at path as sha256 into *program; 0 as runtime_boot_place, *program then holding none. */
static int read_stored(const char *path, const char *sha256, starter_program *program, cJSON **refusal) {
    if (!read_program(path, program)) {
        return 0;
    }
    if (program->bytes != NULL && has_hash(program, sha256)) {
        return 1;
    }
    spisor_memory_release(program->bytes);
    program->bytes = NULL;
    *refusal = changed_refusal(path);
    return 0;
}

/** Reads what the version in directory carries into *program, which holds none when it carries none; 0 as above. */
static int read_carried(const char *directory, starter_program *program, cJSON **refusal) {
    int out_of_memory = 0;
    const char *key_parts[3] = {runtime_platform_key(), "/", RUNTIME_BOOT_STUB_NAME};
    char *key = spisor_joined_text(key_parts, 3);
    const char *segments[2] = {directory, key};
    char *path = key == NULL ? NULL : runtime_joined_segments(segments, 2);
    cJSON *hashes = path == NULL ? NULL : runtime_cache_marked_hashes(directory, &out_of_memory);
    const char *sha256 = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(hashes, key));
    if (path != NULL && hashes == NULL && !out_of_memory) {
        *refusal = changed_refusal(path);
    }
    int read = hashes != NULL && (sha256 == NULL || read_stored(path, sha256, program, refusal));
    cJSON_Delete(hashes);
    spisor_memory_release(path);
    spisor_memory_release(key);
    return read;
}

/** Whether the program at path is this one already; 0 also when memory runs out, *out_of_memory then set. */
static int holds_program(const char *path, const starter_program *program, int *out_of_memory) {
    starter_program placed;
    *out_of_memory = !read_program(path, &placed);
    int same = placed.bytes != NULL && placed.length == program->length &&
               memcmp(placed.bytes, program->bytes, program->length) == 0;
    spisor_memory_release(placed.bytes);
    return same;
}

static spisor_status write_program(const char *path, const starter_program *program) {
    const char *segments[2] = {path, ".."};
    char *folder = runtime_joined_segments(segments, 2);
    spisor_status status = folder == NULL ? SPISOR_OUT_OF_MEMORY : spisor_make_directories(folder);
    spisor_memory_release(folder);
    return status == SPISOR_OK ? spisor_replace_file(path, program->bytes, program->length) : status;
}

/** @implNote Made runnable also when it is there already, for an install may have been stopped after the write. */
static int put_in_place(const char *path, const starter_program *program, cJSON **refusal) {
    int out_of_memory = 0;
    int is_there = holds_program(path, program, &out_of_memory);
    spisor_status status = out_of_memory ? SPISOR_OUT_OF_MEMORY : is_there ? SPISOR_OK : write_program(path, program);
    if (status == SPISOR_OK && !runtime_make_runnable(path)) {
        status = SPISOR_REFUSED;
    }
    if (status == SPISOR_REFUSED) {
        const char *parts[2] = {"spisor-boot could not be put at ", path};
        *refusal = spisor_refusal_json(parts, 2, PLACEMENT_FIX);
    }
    return status == SPISOR_OK;
}

int runtime_boot_place(const char *cache, const char *version, cJSON **refusal) {
    *refusal = NULL;
    starter_program program = {NULL, 0};
    char *directory = runtime_bundle_version_directory(cache, RUNTIME_ECOSYSTEM_HOST_ID, version, refusal);
    char *path = directory == NULL ? NULL : runtime_boot_stub_path(cache);
    int placed = path != NULL && spisor_restore_set_aside(path) != SPISOR_OUT_OF_MEMORY &&
                 read_carried(directory, &program, refusal) &&
                 (program.bytes == NULL || put_in_place(path, &program, refusal));
    spisor_memory_release(program.bytes);
    spisor_memory_release(path);
    spisor_memory_release(directory);
    return placed;
}
