#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdlib.h>
#include <string.h>

#include "cli/refusal.h"
#include "cli/output.h"
#include "cli/words.h"
#include "boot.h"
#include "allocation.h"
#include "host_advice.h"
#include "cli/child.h"
#include "host_service.h"
#include "host_output.h"
#include "spisor/json_allocation.h"
#include "cli/own_executable.h"
#include "paths.h"
#include "runnable.h"
#include "spisor/path.h"

#if defined(_WIN32)
#include "cli/arguments.h"
#endif

#define NO_HOST_FIX "pass the host id first: spisor-boot <host-id> <arguments>"

/**
 * The cache this stub boots from: it lives at <cache>/boot/spisor-boot, so the cache is two folders up.
 *
 * @implNote Read from where the stub lies rather than from the environment, so a command shim run under
 * another SPISOR_CACHE still boots the version its own install recorded.
 */
static char *own_cache(void) {
    char *executable = cli_own_executable();
    const char *segments[3] = {executable, "..", ".."};
    char *cache = executable == NULL ? NULL : spisor_path_join(RUNTIME_HOST_IS_WINDOWS, segments, 3);
    spisor_memory_release(executable);
    return cache;
}

/** What a fix printed here names: an installed spisor-host, as the stub starts none that the record does not name. */
static char *host_to_name(void) {
    int out_of_memory = 0;
    char *cache = own_cache();
    char *executable = cache == NULL ? NULL : runtime_host_to_name(cache, &out_of_memory);
    spisor_memory_release(cache);
    return executable;
}

/** The arguments to pass through as an array of strings; NULL when memory runs out. */
static cJSON *passed_arguments(int count, char **arguments) {
    cJSON *passed = cJSON_CreateArray();
    for (int index = 0; passed != NULL && index < count; index++) {
        cJSON *argument = cJSON_CreateString(arguments[index]);
        if (argument == NULL || !cJSON_AddItemToArray(passed, argument)) {
            cJSON_Delete(argument);
            cJSON_Delete(passed);
            passed = NULL;
        }
    }
    return passed;
}

/**
 * Runs the version of host argument 0 its boot hint names, with the rest of the arguments passed through.
 */
static int boot(int count, char **arguments) {
    host_name_program_by(host_to_name);
    if (count < 1 || arguments[0][0] == 0) {
        const char *parts[1] = {"no host id was given"};
        return cli_refuse(cli_refusal(parts, 1, NO_HOST_FIX));
    }
    char *cache = own_cache();
    cJSON *refusal = NULL;
    cJSON *resolved = cache == NULL ? NULL : runtime_boot_resolve_host(cache, arguments[0], &refusal);
    cJSON *passed = resolved == NULL ? NULL : passed_arguments(count - 1, arguments + 1);
    spisor_memory_release(cache);
    if (passed != NULL && !runtime_make_runnable(host_text(resolved, "executable"))) {
        const char *parts[2] = {host_text(resolved, "executable"), " cannot be made runnable"};
        refusal = cli_refusal(parts, 2,
                                  "check that the cache SPISOR_CACHE names is writable, then run the command again");
    } else if (passed != NULL) {
        refusal = cli_replace_process(host_text(resolved, "executable"), passed, NULL);
    }
    cJSON_Delete(passed);
    cJSON_Delete(resolved);
    return cli_refuse(refusal);
}

#if defined(_WIN32)

int wmain(int count, wchar_t **wide) {
    spisor_json_use_library_allocator();
    char **arguments = cli_utf8_arguments(count, wide);
    int code = arguments == NULL ? CLI_EXIT_MISUSED : boot(count - 1, arguments + 1);
    cli_free_arguments(arguments, count);
    return code;
}

#else

int main(int count, char **arguments) {
    spisor_json_use_library_allocator();
    return boot(count - 1, arguments + 1);
}

#endif
