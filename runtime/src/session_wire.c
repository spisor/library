#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "session_wire.h"
#include "allocation.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cache_refusal.h"
#include "file_times.h"
#include "host_path.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"
#include "random_value.h"
#include "host_references.h"
#include "spisor/file.h"

#if !defined(_WIN32)
#include <errno.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#define WIRE_FOLDER "wire"
#define RECORD_EXTENSION ".json"
#define WIRE_FIX "start the loader again with spisor-host launch, which makes the session's crossings first"
#define FOLDER_FIX "remove the wire folder in the state place, or make it a folder only you can open, then try again"
#define RANDOM_HEX_LENGTH 16
#define SOCKET_SUFFIX ".sock"
#define LOCK_SUFFIX ".lock"
#define PIPE_PREFIX "\\\\.\\pipe\\spisor-"

static cJSON *refused(const char *first, const char *second, const char *fix) {
    const char *parts[2] = {first, second};
    return runtime_cache_refusal(parts, 2, fix);
}

static char *wire_folder(const char *state) {
    return runtime_joined(state, WIRE_FOLDER);
}

static char *record_path(const char *state, const char *host_id) {
    char name[512];
    char *folder = runtime_is_plain_host_id(host_id) && strlen(host_id) < sizeof name - sizeof RECORD_EXTENSION
                       ? wire_folder(state)
                       : NULL;
    char *path = NULL;
    if (folder != NULL) {
        snprintf(name, sizeof name, "%s" RECORD_EXTENSION, host_id);
        path = runtime_joined(folder, name);
    }
    spisor_memory_release(folder);
    return path;
}

/** 1 with hex filled with RANDOM_HEX_LENGTH digits and a NUL; 0 when the random source gave none. */
static int random_hex(char *hex) {
    uint64_t value = 0;
    if (!runtime_random_64(&value)) {
        return 0;
    }
    snprintf(hex, RANDOM_HEX_LENGTH + 1, "%016" PRIx64, value);
    return 1;
}

#if defined(_WIN32)

static int is_users_folder(const char *folder, cJSON **refusal) {
    spisor_status made = spisor_make_directories(folder);
    if (made == SPISOR_REFUSED) {
        *refusal = refused("the wire folder could not be made at ", folder, FOLDER_FIX);
    }
    return made == SPISOR_OK;
}

static char *endpoint_in(const char *folder, const char *hex, cJSON **refusal) {
    char name[sizeof PIPE_PREFIX + 2 * RANDOM_HEX_LENGTH];
    char second[RANDOM_HEX_LENGTH + 1];
    char *endpoint;
    (void)folder;
    if (!random_hex(second)) {
        *refusal = runtime_refusal("the operating system's random source gave nothing for an endpoint's name",
                                   "try the launch again");
        return NULL;
    }
    snprintf(name, sizeof name, PIPE_PREFIX "%s%s", hex, second);
    endpoint = spisor_memory_allocate(strlen(name) + 1);
    if (endpoint != NULL) {
        strcpy(endpoint, name);
    }
    return endpoint;
}

static void remove_endpoint(const char *folder, const char *endpoint) {
    (void)folder;
    (void)endpoint;
}

#else

static int is_private_folder(const struct stat *found) {
    return S_ISDIR(found->st_mode) && found->st_uid == geteuid() && (found->st_mode & 077) == 0;
}

static int is_users_folder(const char *folder, cJSON **refusal) {
    struct stat found;
    spisor_status made = spisor_make_directories(folder);
    if (made == SPISOR_OUT_OF_MEMORY) {
        return 0;
    }
    if (made == SPISOR_OK && lstat(folder, &found) == 0 && S_ISDIR(found.st_mode) && found.st_uid == geteuid() &&
        (found.st_mode & 077) != 0) {
        chmod(folder, 0700);
    }
    if (made != SPISOR_OK || lstat(folder, &found) != 0 || !is_private_folder(&found)) {
        *refusal = refused("the wire folder is not a folder only you can open: ", folder, FOLDER_FIX);
        return 0;
    }
    return 1;
}

static char *endpoint_in(const char *folder, const char *hex, cJSON **refusal) {
    char name[RANDOM_HEX_LENGTH + sizeof SOCKET_SUFFIX];
    char *endpoint;
    snprintf(name, sizeof name, "%s" SOCKET_SUFFIX, hex);
    endpoint = runtime_joined(folder, name);
    if (endpoint != NULL && strlen(endpoint) >= sizeof(((struct sockaddr_un *)0)->sun_path)) {
        char limit[96];
        snprintf(limit, sizeof limit, " is longer than the %u bytes this system's socket address holds",
                 (unsigned)(sizeof(((struct sockaddr_un *)0)->sun_path) - 1));
        const char *parts[3] = {"the session's socket path ", endpoint, limit};
        *refusal = runtime_cache_refusal(parts, 3, "set SPISOR_STATE to a shorter folder, then try again");
        spisor_memory_release(endpoint);
        endpoint = NULL;
    }
    return endpoint;
}

/** Removes the socket at endpoint and its lock, only ever a socket this file names directly inside folder. */
static void remove_endpoint(const char *folder, const char *endpoint) {
    char lock[4096];
    size_t length = strlen(folder);
    int inside = endpoint != NULL && strncmp(endpoint, folder, length) == 0 && endpoint[length] == '/' &&
                 strchr(endpoint + length + 1, '/') == NULL && strlen(endpoint) > sizeof SOCKET_SUFFIX &&
                 strcmp(endpoint + strlen(endpoint) - (sizeof SOCKET_SUFFIX - 1), SOCKET_SUFFIX) == 0;
    if (!inside || strlen(endpoint) + sizeof LOCK_SUFFIX > sizeof lock) {
        return;
    }
    unlink(endpoint);
    snprintf(lock, sizeof lock, "%s" LOCK_SUFFIX, endpoint);
    unlink(lock);
}

#endif

/** Removes the endpoints in folder of the record at path once the run record that made it is gone. */
static void remove_stale_endpoints(const char *folder, const char *path) {
    int out_of_memory = 0;
    cJSON *record = runtime_read_node_json(path, &out_of_memory);
    const char *run_record = runtime_json_text(record, "runRecord");
    const cJSON *endpoint;
    if (run_record != NULL && spisor_probe_file(run_record) == SPISOR_FILE_MISSING) {
        cJSON_ArrayForEach(endpoint, cJSON_GetObjectItemCaseSensitive(record, "endpoints")) {
            remove_endpoint(folder, cJSON_GetStringValue(endpoint));
        }
    }
    cJSON_Delete(record);
}

static cJSON *endpoints_of(const char *folder, const cJSON *exporting, cJSON **refusal) {
    cJSON *endpoints = cJSON_CreateObject();
    const cJSON *language;
    cJSON_ArrayForEach(language, exporting) {
        char hex[RANDOM_HEX_LENGTH + 1];
        int drawn = endpoints != NULL && random_hex(hex);
        char *endpoint = drawn ? endpoint_in(folder, hex, refusal) : NULL;
        if (endpoints != NULL && !drawn) {
            *refusal = runtime_refusal("the operating system's random source gave nothing for an endpoint's name",
                                       "try the launch again");
        }
        if (endpoint == NULL || cJSON_AddStringToObject(endpoints, language->valuestring, endpoint) == NULL) {
            spisor_memory_release(endpoint);
            cJSON_Delete(endpoints);
            return NULL;
        }
        spisor_memory_release(endpoint);
    }
    return endpoints;
}

/** RUNTIME_SESSION_SECRET_BYTES random bytes as lowercase hexadecimal, freed; NULL with *refusal set or out of memory. */
static char *secret_hex(cJSON **refusal) {
    char *secret = spisor_memory_allocate(RUNTIME_SESSION_SECRET_BYTES * 2 + 1);
    for (size_t at = 0; secret != NULL && at < RUNTIME_SESSION_SECRET_BYTES * 2; at += RANDOM_HEX_LENGTH) {
        if (!random_hex(secret + at)) {
            *refusal = runtime_refusal("the operating system's random source gave nothing for the session's secret",
                                       "try the launch again");
            spisor_memory_release(secret);
            secret = NULL;
        }
    }
    return secret;
}

static cJSON *record_of(const char *folder, const char *run_record, const cJSON *exporting, cJSON **refusal) {
    char *secret = secret_hex(refusal);
    cJSON *endpoints = secret == NULL ? NULL : endpoints_of(folder, exporting, refusal);
    cJSON *record = endpoints == NULL ? NULL : cJSON_CreateObject();
    int built = record != NULL && runtime_add_owned(record, "endpoints", endpoints) &&
                cJSON_AddStringToObject(record, "runRecord", run_record) != NULL &&
                cJSON_AddNumberToObject(record, "madeAt", runtime_now_milliseconds()) != NULL &&
                cJSON_AddStringToObject(record, "secret", secret) != NULL;
    if (record == NULL) {
        cJSON_Delete(endpoints);
    }
    if (secret != NULL) {
        memset(secret, 0, strlen(secret));
    }
    spisor_memory_release(secret);
    if (!built) {
        cJSON_Delete(record);
        return NULL;
    }
    return record;
}

static int written(const char *path, const cJSON *record, cJSON **refusal) {
    char *text = cJSON_PrintUnformatted(record);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY
                                        : spisor_replace_private_file(path, (const uint8_t *)text, strlen(text));
    if (status == SPISOR_REFUSED) {
        *refusal = refused("the session's wire record could not be written at ", path, FOLDER_FIX);
    }
    if (text != NULL) {
        memset(text, 0, strlen(text));
    }
    cJSON_free(text);
    return status == SPISOR_OK;
}

cJSON *runtime_make_session_wire(const char *state, const char *host_id, const char *run_record,
                                 const cJSON *exporting, cJSON **refusal) {
    char *folder = wire_folder(state);
    char *path = folder == NULL ? NULL : record_path(state, host_id);
    cJSON *record = NULL;
    *refusal = NULL;
    if (path != NULL && is_users_folder(folder, refusal)) {
        remove_stale_endpoints(folder, path);
        record = record_of(folder, run_record, exporting, refusal);
    }
    if (record != NULL && !written(path, record, refusal)) {
        cJSON_Delete(record);
        record = NULL;
    }
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return record;
}

static int is_session_wire(const cJSON *record) {
    const char *secret = runtime_json_text(record, "secret");
    const cJSON *endpoints = cJSON_GetObjectItemCaseSensitive(record, "endpoints");
    const cJSON *endpoint;
    int shaped = runtime_json_nonempty_text(record, "runRecord") != NULL &&
                 cJSON_IsNumber(cJSON_GetObjectItemCaseSensitive(record, "madeAt")) && secret != NULL &&
                 strlen(secret) == RUNTIME_SESSION_SECRET_BYTES * 2 && cJSON_IsObject(endpoints);
    cJSON_ArrayForEach(endpoint, endpoints) {
        shaped = shaped && runtime_json_is_nonempty_text(endpoint);
    }
    return shaped;
}

cJSON *runtime_read_session_wire(const char *state, const char *host_id, cJSON **refusal) {
    char *path = record_path(state, host_id);
    int out_of_memory = path == NULL;
    cJSON *record = path == NULL ? NULL : runtime_read_node_json(path, &out_of_memory);
    int shaped = !out_of_memory && is_session_wire(record);
    int live = shaped && spisor_probe_file(runtime_json_text(record, "runRecord")) != SPISOR_FILE_MISSING;
    *refusal = NULL;
    if (!out_of_memory && !shaped) {
        *refusal = refused("no session made crossings for its layers in ", path, WIRE_FIX);
    } else if (shaped && !live) {
        const char *parts[3] = {"the session whose crossings are recorded in ", path, " no longer runs"};
        *refusal = runtime_cache_refusal(parts, 3, WIRE_FIX);
    }
    if (!live) {
        cJSON_Delete(record);
        record = NULL;
    }
    spisor_memory_release(path);
    return record;
}
