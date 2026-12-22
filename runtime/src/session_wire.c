#include "session_wire.h"
#include "allocation.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "cache_refusal.h"
#include "host_path.h"
#include "host_references.h"
#include "hosts_layers.h"
#include "json_members.h"
#include "json_service.h"
#include "node_json_file.h"
#include "prepared_undo.h"
#include "random_value.h"
#include "session_endpoint.h"
#include "session_layers.h"
#include "spisor/file.h"

#define WIRE_FOLDER "wire"
#define RECORD_EXTENSION ".json"
#define WIRE_FIX "start the loader again with spisor-host launch, which makes the session's crossings first"
#define RECORD_FIX "check that SPISOR_STATE names a writable folder, then try again"
#define RANDOM_WORD_LENGTH 16

static char *wire_folder(const runtime_session_place *place) {
    return runtime_joined(place->state, WIRE_FOLDER);
}

/** The record's path, freed; NULL when memory runs out or host_id names no plain file. */
static char *record_path(const runtime_session_place *place) {
    char name[512];
    char *folder = runtime_is_plain_host_id(place->host_id) && strlen(place->host_id) < sizeof name - sizeof RECORD_EXTENSION
                       ? wire_folder(place)
                       : NULL;
    char *path = NULL;
    if (folder != NULL) {
        snprintf(name, sizeof name, "%s" RECORD_EXTENSION, place->host_id);
        path = runtime_joined(folder, name);
    }
    spisor_memory_release(folder);
    return path;
}

/** 1 with hex filled with length digits, a multiple of 16, and a NUL; 0 with *refusal set or out of memory. */
static int random_hex(char *hex, size_t length, cJSON **refusal) {
    for (size_t at = 0; at < length; at += RANDOM_WORD_LENGTH) {
        uint64_t value = 0;
        if (!runtime_random_64(&value)) {
            *refusal = runtime_refusal("the operating system's random source gave nothing for the session's secret",
                                       "try the launch again");
            return 0;
        }
        snprintf(hex + at, RANDOM_WORD_LENGTH + 1, "%016" PRIx64, value);
    }
    return 1;
}

static int hex_digit(char digit) {
    return digit >= '0' && digit <= '9' ? digit - '0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
}

int runtime_session_secret(const char *hex, uint8_t bytes[RUNTIME_SESSION_SECRET_BYTES]) {
    if (hex == NULL || strlen(hex) != RUNTIME_SESSION_SECRET_BYTES * 2) {
        return 0;
    }
    for (size_t at = 0; at < RUNTIME_SESSION_SECRET_BYTES; at++) {
        int high = hex_digit(hex[2 * at]);
        int low = hex_digit(hex[2 * at + 1]);
        if (high < 0 || low < 0) {
            return 0;
        }
        bytes[at] = (uint8_t)(high * 16 + low);
    }
    return 1;
}

static int is_session_wire(const cJSON *record) {
    const char *secret = runtime_json_text(record, "secret");
    const cJSON *endpoints = cJSON_GetObjectItemCaseSensitive(record, "endpoints");
    const cJSON *endpoint;
    int shaped =
        secret != NULL && strlen(secret) == RUNTIME_SESSION_SECRET_BYTES * 2 && cJSON_IsObject(endpoints);
    cJSON_ArrayForEach(endpoint, endpoints) {
        shaped = shaped && runtime_json_is_nonempty_text(endpoint);
    }
    return shaped;
}

cJSON *runtime_session_wire(const runtime_session_place *place, int *out_of_memory) {
    char *path = record_path(place);
    cJSON *record = NULL;
    *out_of_memory = path == NULL;
    if (path != NULL) {
        record = runtime_read_node_json(path, out_of_memory);
    }
    if (record != NULL && !is_session_wire(record)) {
        cJSON_Delete(record);
        record = NULL;
    }
    spisor_memory_release(path);
    return record;
}

static spisor_status write_record(const char *path, const cJSON *record) {
    char *text = cJSON_PrintUnformatted(record);
    spisor_status status = text == NULL ? SPISOR_OUT_OF_MEMORY
                                        : spisor_replace_private_file(path, (const uint8_t *)text, strlen(text));
    if (text != NULL) {
        memset(text, 0, strlen(text));
    }
    cJSON_free(text);
    return status;
}

/** Writes record, or removes it once it names no endpoint; 0 with *refusal set or out of memory. */
static int is_recorded(const runtime_session_place *place, const cJSON *record, cJSON **refusal) {
    char *path = record_path(place);
    int empty = cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(record, "endpoints")) == 0;
    spisor_status status = path == NULL ? SPISOR_OUT_OF_MEMORY
                           : !empty    ? write_record(path, record)
                           : spisor_remove_file_in_place(path) ? SPISOR_OK
                                                               : SPISOR_REFUSED;
    if (status == SPISOR_REFUSED) {
        const char *parts[2] = {"the session's wire record could not be written at ", path};
        *refusal = runtime_cache_refusal(parts, 2, RECORD_FIX);
    }
    spisor_memory_release(path);
    return status == SPISOR_OK;
}

/** Whether the layer runs what needs names for language, which any does when needs names nothing for it. */
static int runs_what_is_needed(const runtime_session_layer *layer, const cJSON *needs, const char *language) {
    const cJSON *needed = cJSON_GetObjectItemCaseSensitive(needs, language);
    return needed == NULL ||
           cJSON_Compare(needed, cJSON_GetObjectItemCaseSensitive(runtime_layer_session(layer), "run"), 1);
}

/** 1 when the layer of language belongs to the session of endpoints, 0 when not, -1 when memory runs out. */
static int belongs(const runtime_session_place *place, const char *language, const cJSON *endpoints, const cJSON *needs) {
    char *identity = runtime_run_identity(place->host_id, language, place->front_door);
    runtime_session_layer layer;
    int read = identity != NULL && runtime_read_session_layer(place->state, identity, &layer);
    int whole = read && runtime_is_layer_whole(&layer, language, endpoints) && runs_what_is_needed(&layer, needs, language);
    if (read) {
        runtime_free_session_layer(&layer);
    }
    spisor_memory_release(identity);
    return read ? whole : -1;
}

/** Drops from endpoints the first layer that does not belong: 1 when one was, 0 when each does, -1 out of memory. */
static int dropped_one(const runtime_session_place *place, cJSON *endpoints, const cJSON *needs) {
    cJSON *endpoint;
    cJSON_ArrayForEach(endpoint, endpoints) {
        int belonging = belongs(place, endpoint->string, endpoints, needs);
        if (belonging < 0) {
            return -1;
        }
        if (!belonging) {
            runtime_remove_endpoint(endpoint->valuestring);
            cJSON_Delete(cJSON_DetachItemViaPointer(endpoints, endpoint));
            return 1;
        }
    }
    return 0;
}

int runtime_settle_session_wire(const runtime_session_place *place, const cJSON *needs, cJSON **refusal) {
    int out_of_memory = 0;
    int dropped = 1;
    int changed = 0;
    *refusal = NULL;
    cJSON *record = runtime_session_wire(place, &out_of_memory);
    if (record == NULL) {
        return !out_of_memory;
    }
    while (dropped > 0) {
        dropped = dropped_one(place, cJSON_GetObjectItemCaseSensitive(record, "endpoints"), needs);
        changed = changed || dropped > 0;
    }
    int settled = dropped == 0 && (!changed || is_recorded(place, record, refusal));
    cJSON_Delete(record);
    return settled;
}

/** A record of a new secret naming no endpoint yet; NULL with *refusal set or out of memory. */
static cJSON *new_record(cJSON **refusal) {
    char secret[RUNTIME_SESSION_SECRET_BYTES * 2 + 1];
    cJSON *record = random_hex(secret, sizeof secret - 1, refusal) ? cJSON_CreateObject() : NULL;
    int built = record != NULL && cJSON_AddStringToObject(record, "secret", secret) != NULL &&
                cJSON_AddObjectToObject(record, "endpoints") != NULL;
    memset(secret, 0, sizeof secret);
    if (!built) {
        cJSON_Delete(record);
        return NULL;
    }
    return record;
}

static int add_endpoint(const runtime_session_place *place, const char *folder, cJSON *endpoints, const char *language,
                        cJSON **refusal) {
    char name[RUNTIME_ENDPOINT_NAME_LENGTH + 1];
    char *endpoint = random_hex(name, RUNTIME_ENDPOINT_NAME_LENGTH, refusal)
                         ? runtime_new_endpoint(folder, place->environment, name, refusal)
                         : NULL;
    int added = endpoint != NULL && cJSON_AddStringToObject(endpoints, language, endpoint) != NULL;
    spisor_memory_release(endpoint);
    return added;
}

/** Names an endpoint in record for each of languages it lacks, recording it when it named any; 0 as is_recorded. */
static int is_completed(const runtime_session_place *place, const char *folder, cJSON *record, const cJSON *languages,
                        cJSON **refusal) {
    cJSON *endpoints = cJSON_GetObjectItemCaseSensitive(record, "endpoints");
    const cJSON *language;
    int named = 0;
    cJSON_ArrayForEach(language, languages) {
        if (runtime_json_text(endpoints, language->valuestring) != NULL) {
            continue;
        }
        if (!add_endpoint(place, folder, endpoints, language->valuestring, refusal)) {
            return 0;
        }
        named = 1;
    }
    return !named || is_recorded(place, record, refusal);
}

static cJSON *completed_wire(const runtime_session_place *place, const cJSON *languages, int makes, cJSON **refusal) {
    int out_of_memory = 0;
    *refusal = NULL;
    char *folder = wire_folder(place);
    cJSON *record = folder == NULL ? NULL : runtime_session_wire(place, &out_of_memory);
    if (record == NULL && folder != NULL && !out_of_memory) {
        if (makes) {
            record = new_record(refusal);
        } else {
            const char *parts[2] = {"no session made crossings for the layers of ", place->host_id};
            *refusal = runtime_cache_refusal(parts, 2, WIRE_FIX);
        }
    }
    if (record != NULL && (!runtime_make_users_folder(folder, refusal) ||
                           !is_completed(place, folder, record, languages, refusal))) {
        cJSON_Delete(record);
        record = NULL;
    }
    spisor_memory_release(folder);
    return record;
}

cJSON *runtime_make_session_wire(const runtime_session_place *place, const cJSON *languages, cJSON **refusal) {
    return completed_wire(place, languages, 1, refusal);
}

cJSON *runtime_read_session_wire(const runtime_session_place *place, const cJSON *languages, cJSON **refusal) {
    return completed_wire(place, languages, 0, refusal);
}
