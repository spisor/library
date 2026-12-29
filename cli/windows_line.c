#include "cli/windows_line.h"

#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "allocation.h"
#include "cli/refusal.h"
#include "cli/windows_command.h"
#include "windows_process.h"

#define DEFAULT_COMMAND_SHELL L"cmd.exe"
#define BATCH_FIX                                                                                                     \
    "install the application as npm, winget or its own installer does, so its program is started without a batch "    \
    "file, or hand it the text another way, such as a file"
#define LONG_LINE_FIX "hand the application the long text another way, such as a file or its standard input"
/** The longest command line cmd.exe runs, and the longest Windows hands a program, each without its ending NUL. */
#define LONGEST_SHELL_LINE 8191
#define LONGEST_LINE 32766

/** The command shell environment names under ComSpec, matched ignoring case, else this process's own, else cmd.exe. */
static wchar_t *command_shell_of(const cJSON *environment) {
    for (const cJSON *entry = environment == NULL ? NULL : environment->child; entry != NULL; entry = entry->next) {
        if (_stricmp(entry->string, "ComSpec") == 0 && cJSON_IsString(entry)) {
            return spisor_windows_text(entry->valuestring);
        }
    }
    DWORD units = GetEnvironmentVariableW(L"ComSpec", NULL, 0);
    wchar_t *shell = spisor_memory_allocate((units == 0 ? wcslen(DEFAULT_COMMAND_SHELL) + 1 : units) * sizeof *shell);
    if (shell != NULL && (units == 0 || GetEnvironmentVariableW(L"ComSpec", shell, units) != units - 1)) {
        wcscpy(shell, DEFAULT_COMMAND_SHELL);
    }
    return shell;
}

/** "shell" /d /s /c "line", the line reaching cmd.exe verbatim. */
static wchar_t *shell_line(const char *batch, const cJSON *arguments, const cJSON *environment) {
    char *narrow_line = cli_command_shell_line(batch, arguments);
    wchar_t *line = narrow_line == NULL ? NULL : spisor_windows_text(narrow_line);
    wchar_t *shell = line == NULL ? NULL : command_shell_of(environment);
    size_t length = shell == NULL ? 0 : wcslen(shell) + wcslen(line) + 16;
    wchar_t *full = shell == NULL ? NULL : spisor_memory_allocate(length * sizeof *full);
    if (full != NULL) {
        swprintf(full, length, L"\"%ls\" /d /s /c %ls", shell, line);
    }
    spisor_memory_release(shell);
    spisor_memory_release(line);
    spisor_memory_release(narrow_line);
    return full;
}

static cJSON *hazard_refusal(const char *batch, const char *hazard, int position) {
    char place[64];
    snprintf(place, sizeof place, "argument %d holds %s", position, hazard);
    const char *parts[4] = {batch, " is a batch file, and ", place,
                            ", which the command shell may act on rather than hand on"};
    return cli_refusal(parts, 4, BATCH_FIX);
}

static cJSON *long_line_refusal(const char *executable, size_t length, int through_shell) {
    char lengths[128];
    snprintf(lengths, sizeof lengths, " could not be started: its command line is %llu characters long, and %s takes %d",
             (unsigned long long)length, through_shell ? "the command shell a batch file runs in" : "Windows",
             through_shell ? LONGEST_SHELL_LINE : LONGEST_LINE);
    const char *parts[2] = {executable, lengths};
    return cli_refusal(parts, 2, through_shell ? BATCH_FIX : LONG_LINE_FIX);
}

/** Why the command could not reach executable whole; NULL when it can, or with *out_of_memory set. */
static cJSON *cut_refusal(const char *executable, const cJSON *arguments, const wchar_t *line, int through_shell,
                          int *out_of_memory) {
    int position = 0;
    const char *hazard = through_shell ? cli_batch_hazard(arguments, &position) : NULL;
    size_t length = wcslen(line);
    int too_long = length > (through_shell ? LONGEST_SHELL_LINE : LONGEST_LINE);
    cJSON *refusal = hazard != NULL ? hazard_refusal(executable, hazard, position)
                     : too_long     ? long_line_refusal(executable, length, through_shell)
                                    : NULL;
    *out_of_memory = refusal == NULL && (hazard != NULL || too_long);
    return refusal;
}

int cli_are_encoded(const cJSON *arguments) {
    const cJSON *argument;
    cJSON_ArrayForEach(argument, arguments) {
        const char *text = cJSON_GetStringValue(argument);
        if (text != NULL && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0) == 0) {
            return 0;
        }
    }
    return 1;
}

cJSON *cli_unencoded_refusal(const char *executable) {
    const char *parts[2] = {executable, " was not started: one of its arguments is no valid UTF-8"};
    return cli_refusal(parts, 2, "write it in UTF-8");
}

wchar_t *cli_windows_line(const char *executable, const cJSON *arguments, const cJSON *environment, cJSON **refusal) {
    int through_shell = cli_needs_command_shell(executable);
    int out_of_memory = 0;
    if (!cli_are_encoded(arguments)) {
        *refusal = cli_unencoded_refusal(executable);
        return NULL;
    }
    wchar_t *line = through_shell ? shell_line(executable, arguments, environment)
                                  : spisor_windows_command_line(executable, arguments);
    *refusal = line == NULL ? NULL : cut_refusal(executable, arguments, line, through_shell, &out_of_memory);
    if (*refusal != NULL || out_of_memory) {
        spisor_memory_release(line);
        return NULL;
    }
    return line;
}
