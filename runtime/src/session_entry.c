#include "session_entry.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cache_refusal.h"
#include "directory_tree.h"
#include "host_path.h"
#include "host_references.h"
#include "json_service.h"
#include "random_value.h"
#include "session_endpoint.h"
#include "spisor/definition.h"
#include "spisor/file.h"

#define WIRE_FOLDER "wire"
#define ENTRY_EXTENSION ".entry"
#define EARLIER_EXTENSION ".entries-before"
#define ENTRY_FIX "check that SPISOR_STATE names a writable folder, then try again"
#define WORD_DIGITS 16
#define SECRET_DIGITS RUNTIME_ENTRY_DIGITS

/** The path of the host's file with this extension, freed; NULL when memory runs out or host_id names no plain file. */
static char *path_of(const char *state, const char *host_id, const char *extension) {
    const char *parts[2] = {host_id, extension};
    char *folder = runtime_is_plain_host_id(host_id) ? runtime_joined(state, WIRE_FOLDER) : NULL;
    char *name = folder == NULL ? NULL : runtime_cache_text(parts, 2);
    char *path = name == NULL ? NULL : runtime_joined(folder, name);
    spisor_memory_release(name);
    spisor_memory_release(folder);
    return path;
}

static char *entry_path(const char *state, const char *host_id) {
    return path_of(state, host_id, ENTRY_EXTENSION);
}

static int is_secret(const char *text, size_t length) {
    return length == SECRET_DIGITS && strspn(text, "0123456789abcdef") == SECRET_DIGITS;
}

char *runtime_read_entry(const char *state, const char *host_id, int *out_of_memory) {
    char *path = entry_path(state, host_id);
    spisor_read_outcome outcome = SPISOR_READ_OUT_OF_MEMORY;
    size_t length = 0;
    char *secret = path == NULL ? NULL : (char *)spisor_read_file_reporting(path, &length, &outcome);
    *out_of_memory = outcome == SPISOR_READ_OUT_OF_MEMORY;
    spisor_memory_release(path);
    if (secret != NULL && !is_secret(secret, length)) {
        spisor_memory_release(secret);
        secret = NULL;
    }
    return secret;
}

static int draw(char secret[SECRET_DIGITS + 1]) {
    for (size_t at = 0; at < SECRET_DIGITS; at += WORD_DIGITS) {
        uint64_t word = 0;
        if (!runtime_random_64(&word)) {
            return 0;
        }
        snprintf(secret + at, WORD_DIGITS + 1, "%016" PRIx64, word);
    }
    return 1;
}

int runtime_read_earlier_entries(const char *state, const char *host_id, runtime_earlier_entries *earlier) {
    char *path = path_of(state, host_id, EARLIER_EXTENSION);
    spisor_read_outcome outcome = SPISOR_READ_OUT_OF_MEMORY;
    size_t length = 0;
    char *kept = path == NULL ? NULL : (char *)spisor_read_file_reporting(path, &length, &outcome);
    earlier->count = 0;
    for (size_t at = 0; kept != NULL && at + SECRET_DIGITS <= length && earlier->count < RUNTIME_EARLIER_ENTRIES;
         at += SECRET_DIGITS) {
        char *secret = earlier->secrets[earlier->count];
        memcpy(secret, kept + at, SECRET_DIGITS);
        secret[SECRET_DIGITS] = '\0';
        earlier->count += is_secret(secret, strlen(secret)) ? 1 : 0;
    }
    spisor_memory_release(kept);
    spisor_memory_release(path);
    return outcome != SPISOR_READ_OUT_OF_MEMORY;
}

static int write_secrets(const char *path, const char *secrets, size_t length, cJSON **refusal) {
    spisor_status status = spisor_replace_private_file(path, (const uint8_t *)secrets, length);
    if (status == SPISOR_REFUSED) {
        const char *parts[2] = {"what lets the session's windows in could not be written at ", path};
        *refusal = runtime_cache_refusal(parts, 2, ENTRY_FIX);
    }
    return status == SPISOR_OK;
}

static int write_new(const char *state, const char *host_id, cJSON **refusal) {
    char secret[SECRET_DIGITS + 1];
    char *folder = runtime_joined(state, WIRE_FOLDER);
    char *path = folder == NULL ? NULL : entry_path(state, host_id);
    int is_ready = path != NULL && runtime_make_users_folder(folder, refusal);
    int is_drawn = is_ready && draw(secret);
    if (is_ready && !is_drawn) {
        *refusal = runtime_refusal("the operating system's random source gave nothing for the session's secret",
                                   "try the launch again");
    }
    int is_written = is_drawn && write_secrets(path, secret, SECRET_DIGITS, refusal);
    spisor_overwrite(secret, sizeof secret);
    spisor_memory_release(path);
    spisor_memory_release(folder);
    return is_written;
}

int runtime_make_entry(const char *state, const char *host_id, cJSON **refusal) {
    int out_of_memory = 0;
    char *secret = runtime_read_entry(state, host_id, &out_of_memory);
    int is_there = secret != NULL;
    *refusal = NULL;
    runtime_free_entry(secret);
    return is_there || (!out_of_memory && write_new(state, host_id, refusal));
}

/** Puts the secret there is before the earlier ones, the oldest given up for it; 0 as runtime_make_entry. */
static int keep_among_earlier(const char *state, const char *host_id, cJSON **refusal) {
    char kept[RUNTIME_EARLIER_ENTRIES * SECRET_DIGITS];
    runtime_earlier_entries earlier = {{{0}}, 0};
    int out_of_memory = 0;
    char *ending = runtime_read_entry(state, host_id, &out_of_memory);
    if (ending == NULL) {
        return !out_of_memory;
    }
    char *path = path_of(state, host_id, EARLIER_EXTENSION);
    int is_read = path != NULL && runtime_read_earlier_entries(state, host_id, &earlier);
    size_t length = SECRET_DIGITS;
    memcpy(kept, ending, SECRET_DIGITS);
    for (size_t index = 0; is_read && index < earlier.count && length < sizeof kept; index++) {
        memcpy(kept + length, earlier.secrets[index], SECRET_DIGITS);
        length += SECRET_DIGITS;
    }
    int is_kept = is_read && write_secrets(path, kept, length, refusal);
    spisor_memory_release(path);
    runtime_free_entry(ending);
    return is_kept;
}

int runtime_renew_entry(const char *state, const char *host_id, cJSON **refusal) {
    char *path = entry_path(state, host_id);
    spisor_file_presence presence = path == NULL ? SPISOR_FILE_OUT_OF_MEMORY : spisor_probe_file(path);
    *refusal = NULL;
    spisor_memory_release(path);
    return presence == SPISOR_FILE_MISSING ||
           (presence != SPISOR_FILE_OUT_OF_MEMORY && keep_among_earlier(state, host_id, refusal) &&
            write_new(state, host_id, refusal));
}

int runtime_remove_entries(const char *state, const char *host_id, cJSON **refusal) {
    static const char *const EXTENSIONS[] = {ENTRY_EXTENSION, EARLIER_EXTENSION};
    *refusal = NULL;
    for (size_t index = 0; index < sizeof EXTENSIONS / sizeof *EXTENSIONS; index++) {
        char *path = path_of(state, host_id, EXTENSIONS[index]);
        runtime_entry_outcome removed = path == NULL ? RUNTIME_ENTRY_OUT_OF_MEMORY : runtime_remove_file_entry(path);
        if (removed != RUNTIME_ENTRY_DONE && removed != RUNTIME_ENTRY_OUT_OF_MEMORY) {
            const char *parts[2] = {"what let the session's windows in could not be deleted at ", path};
            *refusal = runtime_cache_refusal(parts, 2, ENTRY_FIX);
        }
        spisor_memory_release(path);
        if (removed != RUNTIME_ENTRY_DONE) {
            return 0;
        }
    }
    return 1;
}

char *runtime_address_with_entry(const char *address, const char *secret) {
    const char *parts[3] = {address, "/", secret};
    return runtime_cache_text(parts, 3);
}

void runtime_free_entry(char *secret) {
    if (secret != NULL) {
        spisor_overwrite(secret, strlen(secret));
    }
    spisor_memory_release(secret);
}
