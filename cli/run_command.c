#include "cli/run_command.h"

#include "cli/npm_shim.h"
#include "cli/windows_command.h"

#if defined(_WIN32)
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "allocation.h"
#include "cli/refusal.h"
#include "wide_path.h"

static int has_extension(const char *path) {
    const char *name = path + strlen(path);
    while (name > path && strchr("/\\:", name[-1]) == NULL) {
        name--;
    }
    return strchr(name, '.') != NULL;
}

/** The error Windows itself would name for the file at path, which only the command shell starts; 0 where it can. */
static DWORD error_of(const wchar_t *path, int is_named_whole) {
    DWORD attributes = GetFileAttributesW(path);
    return attributes == INVALID_FILE_ATTRIBUTES          ? GetLastError()
           : (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? ERROR_ACCESS_DENIED
           : !is_named_whole                              ? ERROR_BAD_EXE_FORMAT
                                                          : ERROR_SUCCESS;
}

/**
 * Whether the command shell can start command, *refusal then being NULL; 0 with it as for any program that cannot be
 * started, or with NULL when memory runs out.
 */
static int is_startable(const char *command, cJSON **refusal) {
    char reason[64];
    wchar_t *path = spisor_wide_path(command);
    if (path == NULL) {
        return 0;
    }
    DWORD error = error_of(path, has_extension(command));
    spisor_memory_release(path);
    if (error != ERROR_SUCCESS) {
        snprintf(reason, sizeof reason, "Windows error %lu", (unsigned long)error);
        *refusal = cli_start_refusal(command, reason);
    }
    return error == ERROR_SUCCESS;
}
#endif

/**
 * Sets *behind to the start behind command where npm wrote it, NULL for any other; 0 where command cannot be started,
 * with *refusal set, or with it NULL when memory runs out.
 */
static int look_behind(const char *command, const cJSON *arguments, const cJSON *environment, cJSON **behind,
                       cJSON **refusal) {
    int out_of_memory = 0;
#if defined(_WIN32)
    if (cli_needs_command_shell(command)) {
        if (!is_startable(command, refusal)) {
            return 0;
        }
        *behind = cli_npm_shim_start(command, arguments, environment, &out_of_memory);
    }
#endif
    (void)command, (void)arguments, (void)environment, (void)behind, (void)refusal;
    return !out_of_memory;
}

int cli_run_command(const char *command, const cJSON *arguments, const cJSON *environment, const cli_child_watch *watch,
                    int *exit_code, cJSON **refusal) {
    cJSON *behind = NULL;
    *refusal = NULL;
    if (!look_behind(command, arguments, environment, &behind, refusal)) {
        return 0;
    }
    const char *program =
        behind == NULL ? command : cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(behind, "executable"));
    const cJSON *handed = behind == NULL ? arguments : cJSON_GetObjectItemCaseSensitive(behind, "arguments");
    int has_run = cli_run_child(program, handed, environment, NULL, watch, exit_code, refusal);
    cJSON_Delete(behind);
    return has_run;
}
