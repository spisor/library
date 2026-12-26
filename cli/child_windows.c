#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "cli/child.h"
#include "allocation.h"
#include "cli/output.h"
#include "cli/refusal.h"
#include "cli/terminal_state.h"
#include "wide_path.h"
#include "cli/windows_command.h"
#include "cli/windows_line.h"
#include "windows_process.h"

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

void cli_take_errors_silently(void) {
    given_mode = SetErrorMode(SEM_FAILCRITICALERRORS);
    SetErrorMode(given_mode | SEM_FAILCRITICALERRORS);
    is_mode_taken = 1;
}

/**
 * Starts the child with flags, the console of this process and only its standard streams, its input *input when that is
 * not NULL; 1 on success.
 */
static int create(const wchar_t *application, wchar_t *line, wchar_t *block, const cli_stream *input,
                  DWORD extra_flags, PROCESS_INFORMATION *information) {
    HANDLE streams[3] = {input == NULL ? GetStdHandle(STD_INPUT_HANDLE) : *input,
                         GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
    HANDLE handles[3];
    DWORD count = inheritable_streams(streams, handles);
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = spisor_windows_handle_list(handles, count);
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
    int created = attributes != NULL && spisor_windows_create_process(application, line, count > 0, flags, block, NULL,
                                                                       &startup.StartupInfo, information);
    DWORD error = GetLastError();
    if (is_mode_taken) {
        SetErrorMode(own_mode);
    }
    spisor_windows_free_handle_list(attributes);
    SetLastError(error);
    return created;
}

/** Whether the system ended a program with this code, a crash among them; one ended from outside chooses its code. */
static int is_code_of_the_system(int exit_code) {
    return ((DWORD)exit_code & 0xC0000000u) == 0xC0000000u;
}

/** Handles Ctrl+C and Ctrl+Break, which the console delivers to the child as well, so this process waits for it. */
static BOOL WINAPI outlive_stop(DWORD event) {
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

static cJSON *start_refusal(const char *executable, DWORD error) {
    char reason[64];
    snprintf(reason, sizeof reason, "Windows error %lu", (unsigned long)error);
    return cli_start_refusal(executable, reason);
}

/** Waits for process to exit, ticking watch meanwhile; 1 with its exit code, 0 with *error when the wait failed. */
static int wait_for(HANDLE process, const cli_child_watch *watch, int *exit_code, DWORD *error) {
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
    const char *parts[4] = {cli_speaker()->name, " could not wait for ", executable, " to exit: "};
    const char *fix_parts[2] = {reason, "; the application may still be running, so check it before starting it again"};
    char fix[256];
    snprintf(fix, sizeof fix, "%s%s", fix_parts[0], fix_parts[1]);
    return cli_refusal(parts, 4, fix);
}

static int run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                     const cli_stream *input, const cli_child_watch *watch, DWORD extra_flags,
                     int *exit_code, cJSON **refusal) {
    int through_shell = cli_needs_command_shell(executable);
    wchar_t *line = cli_windows_line(executable, arguments, environment, refusal);
    wchar_t *application = through_shell || line == NULL ? NULL : spisor_wide_path(executable);
    wchar_t *block = environment == NULL ? NULL : spisor_windows_environment_block(environment);
    PROCESS_INFORMATION information = {NULL, NULL, 0, 0};
    int prepared = line != NULL && (through_shell || application != NULL) && (environment == NULL || block != NULL);
    cli_terminal_state *terminal = cli_keep_terminal();
    SetConsoleCtrlHandler(outlive_stop, TRUE);
    int created = prepared && create(application, line, block, input, extra_flags, &information);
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
        *exit_code = 0;
        if (!wait_for(information.hProcess, watch, exit_code, &wait_error)) {
            *refusal = wait_refusal(executable, wait_error);
            created = 0;
        }
        CloseHandle(information.hProcess);
    } else if (prepared) {
        *refusal = start_refusal(executable, error);
    }
    if (created && is_code_of_the_system(*exit_code)) {
        cli_restore_terminal(terminal);
    } else {
        cli_leave_terminal(terminal);
    }
    SetConsoleCtrlHandler(outlive_stop, FALSE);
    return created;
}

/**
 * CREATE_NO_WINDOW when this process has no console at all, else nothing, so a child it runs or replaces
 * itself with shares the console it has, a windowless one included.
 *
 * @implNote Without it Windows gives the console child of a console-less process a console window of its
 * own, which flashes open whenever this process was spawned detached. The test is
 * GetConsoleProcessList, not GetConsoleWindow: the latter is NULL in the windowless console a windowsHide
 * spawn makes too, where a console of the child's own cost about 20 ms per hook on Windows Debug.
 */
static DWORD console_flags(void) {
    DWORD attached[1];
    return GetConsoleProcessList(attached, 1) == 0 ? CREATE_NO_WINDOW : 0;
}

int cli_run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                   const cli_stream *input, const cli_child_watch *watch, int *exit_code, cJSON **refusal) {
    return run_child(executable, arguments, environment, input, watch, console_flags(), exit_code, refusal);
}

cJSON *cli_replace_process(const char *executable, const cJSON *arguments, const cli_child_watch *watch) {
    cJSON *refusal = NULL;
    int code = 1;
    if (run_child(executable, arguments, NULL, NULL, watch, console_flags(), &code, &refusal)) {
        exit(code);
    }
    return refusal;
}
