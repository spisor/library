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

/** Whether the shell takes path for the file it names: one without an extension or with an ending dot it does not. */
static int is_named_whole(const char *path) {
    const char *end = path + strlen(path);
    const char *name = end;
    while (name > path && strchr("/\\:", name[-1]) == NULL) {
        name--;
    }
    return strchr(name, '.') != NULL && strchr(". ", end[-1]) == NULL;
}

/** The error Windows names when the file at path, no folder and no link to nothing, is opened to be read; 0 for none. */
static DWORD error_of(const wchar_t *path) {
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError();
    }
    CloseHandle(file);
    return ERROR_SUCCESS;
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
    DWORD error = error_of(path);
    spisor_memory_release(path);
    if (error == ERROR_SUCCESS && !is_named_whole(command)) {
        error = ERROR_BAD_EXE_FORMAT;
    }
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
