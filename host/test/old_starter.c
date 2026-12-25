#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "cJSON.h"
#include "cli/own_executable.h"
#include "platform_key.h"
#include "runnable.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

/**
 * @file
 * Stands in for the spisor-boot of 2026-12-23 where no build of that day is kept: it finds the version of a host in
 * <cache>/hosts/<host id>.json alone, as `git show d963ce74:runtime/src/boot_hint.c` reads it, makes its program runnable
 * and starts it.
 */

static int up_two_folders(char *path) {
    for (int step = 0; step < 2; step++) {
        char *separator = strrchr(path, '/');
        if (separator == NULL) {
            return 0;
        }
        *separator = 0;
    }
    return 1;
}

static cJSON *recorded_for(const char *cache, const char *host_id) {
    char path[4096];
    size_t length = 0;
    spisor_read_outcome outcome = SPISOR_READ_FAILED;
    snprintf(path, sizeof path, "%s/hosts/%s.json", cache, host_id);
    uint8_t *bytes = spisor_read_file_reporting(path, &length, &outcome);
    cJSON *recorded = bytes == NULL ? NULL : cJSON_ParseWithLength((const char *)bytes, length);
    spisor_memory_release(bytes);
    return recorded;
}

static int start(const char *cache, const char *version, char **arguments) {
    char path[4096];
    const char *host_id = arguments[0];
    snprintf(path, sizeof path, "%s/bundles/%s/%s/%s/%s", cache, host_id, version, runtime_platform_key(), host_id);
    arguments[0] = path;
    if (runtime_make_runnable(path)) {
        execv(path, arguments);
    }
    fprintf(stderr, "%s could not be started\n", path);
    return 1;
}

static int boot(const char *cache, char **arguments) {
    cJSON *recorded = recorded_for(cache, arguments[0]);
    const char *version = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(recorded, "host"));
    if (version == NULL) {
        fprintf(stderr, "no host version is recorded for %s in %s\n", arguments[0], cache);
    }
    int code = version == NULL ? 1 : start(cache, version, arguments);
    cJSON_Delete(recorded);
    return code;
}

int main(int count, char **arguments) {
    char *cache = cli_own_executable();
    int code = 1;
    if (count > 1 && cache != NULL && up_two_folders(cache)) {
        code = boot(cache, arguments + 1);
    }
    spisor_memory_release(cache);
    return code;
}
