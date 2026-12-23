#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "host_child.h"
#include "allocation.h"
#include "host_service.h"
#include "host_output.h"
#include "user_home.h"
#include "wide_path.h"
#include "windows_command.h"
#include "windows_process.h"

#define START_FIX "install the application again, or run spisor-host install --catalog <path or url>"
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
        if (runtime_environment_names_match(1, entry->string, "ComSpec") && cJSON_IsString(entry)) {
            return runtime_windows_text(entry->valuestring);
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
    char *narrow_line = host_command_shell_line(batch, arguments);
    wchar_t *line = narrow_line == NULL ? NULL : runtime_windows_text(narrow_line);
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

/** Which of streams, a child's standard ones, are handles, made inheritable, each once; how many. */
static DWORD inheritable_streams(const HANDLE streams[3], HANDLE handles[3]) {
    DWORD count = 0;
    for (int index = 0; index < 3; index++) {
        HANDLE handle = streams[index];
        int known = 0;
        for (DWORD seen = 0; seen < count; seen++) {
            known = known || handles[seen] == handle;
        }
        if (handle != NULL && handle != INVALID_HANDLE_VALUE && !known &&
            SetHandleInformation(handle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
            handles[count++] = handle;
        }
    }
    return count;
}

/** The error mode this process was started with, which the application gets, and whether it was changed since. */
static UINT given_mode;
static int is_mode_taken;

void host_take_errors_silently(void) {
    given_mode = SetErrorMode(SEM_FAILCRITICALERRORS);
    SetErrorMode(given_mode | SEM_FAILCRITICALERRORS);
    is_mode_taken = 1;
}

/**
 * Starts the child with flags, the console of this process and only its standard streams, its input secrets when they are
 * not NULL; 1 on success.
 */
static int create(const wchar_t *application, wchar_t *line, wchar_t *block, const runtime_secret_pipe *secrets,
                  DWORD extra_flags, PROCESS_INFORMATION *information) {
    HANDLE streams[3] = {secrets == NULL ? GetStdHandle(STD_INPUT_HANDLE) : secrets->read_end,
                         GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
    HANDLE handles[3];
    DWORD count = inheritable_streams(streams, handles);
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = runtime_windows_handle_list(handles, count);
    STARTUPINFOEXW startup;
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = streams[0];
    startup.StartupInfo.hStdOutput = streams[1];
    startup.StartupInfo.hStdError = streams[2];
    startup.lpAttributeList = attributes;
    DWORD flags = EXTENDED_STARTUPINFO_PRESENT | (block != NULL ? CREATE_UNICODE_ENVIRONMENT : 0) | extra_flags;
    UINT own_mode = is_mode_taken ? SetErrorMode(given_mode) : 0;
    int created = attributes != NULL && runtime_windows_create_process(application, line, count > 0, flags, block, NULL,
                                                                       &startup.StartupInfo, information);
    DWORD error = GetLastError();
    if (is_mode_taken) {
        SetErrorMode(own_mode);
    }
    runtime_windows_free_handle_list(attributes);
    SetLastError(error);
    return created;
}

/** Handles Ctrl+C and Ctrl+Break, which the console delivers to the child as well, so this process waits for it. */
static BOOL WINAPI outlive_stop(DWORD event) {
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

static cJSON *hazard_refusal(const char *batch, const char *hazard, int position) {
    char place[64];
    snprintf(place, sizeof place, "argument %d holds %s", position, hazard);
    const char *parts[4] = {batch, " is a batch file, and ", place,
                            ", which the command shell may act on rather than hand on"};
    return host_refusal_of(parts, 4, BATCH_FIX);
}

static cJSON *long_line_refusal(const char *executable, size_t length, int through_shell) {
    char lengths[128];
    snprintf(lengths, sizeof lengths, " could not be started: its command line is %llu characters long, and %s takes %d",
             (unsigned long long)length, through_shell ? "the command shell a batch file runs in" : "Windows",
             through_shell ? LONGEST_SHELL_LINE : LONGEST_LINE);
    const char *parts[2] = {executable, lengths};
    return host_refusal_of(parts, 2, through_shell ? BATCH_FIX : LONG_LINE_FIX);
}

/** Why the command could not reach executable whole; NULL when it can, or with *out_of_memory set. */
static cJSON *cut_refusal(const char *executable, const cJSON *arguments, const wchar_t *line, int through_shell,
                          int *out_of_memory) {
    int position = 0;
    const char *hazard = through_shell ? host_batch_hazard(arguments, &position) : NULL;
    size_t length = wcslen(line);
    int too_long = length > (through_shell ? LONGEST_SHELL_LINE : LONGEST_LINE);
    cJSON *refusal = hazard != NULL ? hazard_refusal(executable, hazard, position)
                     : too_long     ? long_line_refusal(executable, length, through_shell)
                                    : NULL;
    *out_of_memory = refusal == NULL && (hazard != NULL || too_long);
    return refusal;
}

static cJSON *start_refusal(const char *executable, DWORD error) {
    char reason[64];
    snprintf(reason, sizeof reason, "Windows error %lu", (unsigned long)error);
    const char *parts[3] = {executable, " could not be started: ", reason};
    return host_refusal_of(parts, 3, START_FIX);
}

/** Waits for process to exit, ticking watch meanwhile; 1 with its exit code, 0 with *error when the wait failed. */
static int wait_for(HANDLE process, const host_child_watch *watch, int *exit_code, DWORD *error) {
    DWORD interval = watch != NULL && watch->tick != NULL ? watch->interval_milliseconds : INFINITE;
    DWORD waited = WAIT_TIMEOUT;
    while ((waited = WaitForSingleObject(process, interval)) == WAIT_TIMEOUT) {
        watch->tick(watch->context);
    }
    DWORD code = STILL_ACTIVE;
    if (waited != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &code) || code == STILL_ACTIVE) {
        *error = waited == WAIT_OBJECT_0 ? GetLastError() : waited;
        return 0;
    }
    *exit_code = (int)code;
    return 1;
}

static cJSON *wait_refusal(const char *executable, DWORD error) {
    char reason[64];
    snprintf(reason, sizeof reason, "Windows error %lu", (unsigned long)error);
    const char *parts[3] = {"spisor could not wait for ", executable, " to exit: "};
    const char *fix_parts[2] = {reason, "; the application may still be running, so check it before starting it again"};
    char fix[256];
    snprintf(fix, sizeof fix, "%s%s", fix_parts[0], fix_parts[1]);
    return host_refusal_of(parts, 3, fix);
}

static int run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                     const runtime_secret_pipe *secrets, const host_child_watch *watch, DWORD extra_flags,
                     int *exit_code, cJSON **refusal) {
    int through_shell = host_needs_command_shell(executable);
    wchar_t *application = through_shell ? NULL : spisor_wide_path(executable);
    wchar_t *line = through_shell ? shell_line(executable, arguments, environment)
                                  : runtime_windows_command_line(executable, arguments);
    wchar_t *block = environment == NULL ? NULL : runtime_windows_environment_block(environment);
    PROCESS_INFORMATION information = {NULL, NULL, 0, 0};
    int prepared = line != NULL && (through_shell || application != NULL) && (environment == NULL || block != NULL);
    int out_of_memory = 0;
    *refusal = prepared ? cut_refusal(executable, arguments, line, through_shell, &out_of_memory) : NULL;
    prepared = prepared && *refusal == NULL && !out_of_memory;
    SetConsoleCtrlHandler(outlive_stop, TRUE);
    int created = prepared && create(application, line, block, secrets, extra_flags, &information);
    DWORD error = created ? ERROR_SUCCESS : GetLastError();
    spisor_memory_release(block);
    spisor_memory_release(line);
    spisor_memory_release(application);
    if (created) {
        CloseHandle(information.hThread);
        if (watch != NULL && watch->started != NULL) {
            watch->started((double)information.dwProcessId, watch->context);
        }
        DWORD wait_error = ERROR_SUCCESS;
        if (!wait_for(information.hProcess, watch, exit_code, &wait_error)) {
            *refusal = wait_refusal(executable, wait_error);
            created = 0;
        }
        CloseHandle(information.hProcess);
    } else if (prepared) {
        *refusal = start_refusal(executable, error);
    }
    SetConsoleCtrlHandler(outlive_stop, FALSE);
    return created;
}

/**
 * CREATE_NO_WINDOW when this process has no console at all, else nothing, so a child it runs or replaces
 * itself with shares the console it has, a windowless one included.
 *
 * @implNote Without it Windows gives the console child of a console-less process a console window of its
 * own, which flashes open whenever spisor-host or spisor-boot is spawned detached. The test is
 * GetConsoleProcessList, not GetConsoleWindow: the latter is NULL in the windowless console a windowsHide
 * spawn makes too, where a console of the child's own cost about 20 ms per hook on Windows Debug.
 */
static DWORD console_flags(void) {
    DWORD attached[1];
    return GetConsoleProcessList(attached, 1) == 0 ? CREATE_NO_WINDOW : 0;
}

int host_run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                   const runtime_secret_pipe *secrets, const host_child_watch *watch, int *exit_code, cJSON **refusal) {
    return run_child(executable, arguments, environment, secrets, watch, console_flags(), exit_code, refusal);
}

cJSON *host_replace_process(const char *executable, const cJSON *arguments, const host_child_watch *watch) {
    cJSON *refusal = NULL;
    int code = 1;
    if (run_child(executable, arguments, NULL, NULL, watch, console_flags(), &code, &refusal)) {
        exit(code);
    }
    return refusal;
}
