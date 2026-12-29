#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "cJSON.h"
#include "check.h"
#include "cli/run_command.h"
#include "spisor/file.h"
#include "spisor/path.h"

#define WIDE_TEXT(text) L##text
#define WIDE(text) WIDE_TEXT(text)

/** @file A command in the terminal, also where npm wrote a batch file for it. */

static const char *message_of(const cJSON *refusal) {
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    return message == NULL ? "(no message)" : message;
}

/** Runs command as `graft say <what> "" <code>`; its exit code, or -1 where it was refused with expected in the message. */
static int code_or_refusal(const char *command, const char *what, const char *code, const char *expected) {
    const char *words[] = {"say", what, "", code};
    cJSON *arguments = cJSON_CreateStringArray(words, 4);
    cJSON *refusal = NULL;
    int exit_code = -1;
    int has_run = cli_run_command(command, arguments, NULL, NULL, &exit_code, &refusal);
    if (has_run != (refusal == NULL) || (!has_run && strstr(message_of(refusal), expected) == NULL)) {
        fprintf(stderr, "%s: ran %d, refused with \"%s\", expected \"%s\"\n", command, has_run, message_of(refusal), expected);
        check_failures++;
    }
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
    return has_run ? exit_code : -1;
}

static int code_of(const char *command, const char *what, const char *code) {
    return code_or_refusal(command, what, code, "");
}

static void a_command_runs_to_its_end(void) {
    CHECK(code_of(GRAFT_PATH, "plum\n", "4") == 4);
    CHECK(code_of(SCRATCH_PATH "/nowhere.exe", "plum\n", "4") == -1);
}

#if defined(_WIN32)
/** The command shell would refuse or act on such an argument, so it comes through only where none stands between. */
static void what_npm_wrote_is_started_without_the_shell(void) {
    static const char SHIM[] = "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\n"
                               "CALL :find_dp0\r\n\"%dp0%\\graft.exe\"   %*\r\n";
    static const char OTHER[] = "@exit /b 4\r\n";
    CHECK(spisor_make_directories(SCRATCH_PATH) == SPISOR_OK);
    CHECK(CopyFileA(GRAFT_PATH, SCRATCH_PATH "/graft.exe", FALSE));
    CHECK(spisor_replace_file(SCRATCH_PATH "/graft.cmd", (const uint8_t *)SHIM, sizeof SHIM - 1) == SPISOR_OK);
    CHECK(spisor_replace_file(SCRATCH_PATH "/other.cmd", (const uint8_t *)OTHER, sizeof OTHER - 1) == SPISOR_OK);
    CHECK(code_of(SCRATCH_PATH "/graft.cmd", "a\nb & %PATH%\n", "4") == 4);
    CHECK(code_of(SCRATCH_PATH "/other.cmd", "plum", "0") == 4);
    CHECK(code_or_refusal(SCRATCH_PATH "/other.cmd", "a\nb", "0", "is a batch file") == -1);
}

static void what_the_shell_would_not_find_is_refused_as_any_program(void) {
    static const char SCRIPT[] = "#!/bin/sh\n";
    CHECK(spisor_make_directories(SCRATCH_PATH "/folder.cmd") == SPISOR_OK);
    CHECK(spisor_replace_file(SCRATCH_PATH "/script", (const uint8_t *)SCRIPT, sizeof SCRIPT - 1) == SPISOR_OK);
    CHECK(code_or_refusal(SCRATCH_PATH "/nowhere.cmd", "plum", "0", "could not be started: Windows error 2") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/nowhere.cmd", "a & b", "0", "could not be started: Windows error 2") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/nowhere", "plum", "0", "could not be started: Windows error 2") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/nowhere/x.cmd", "plum", "0", "could not be started: Windows error 3") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/folder.cmd", "plum", "0", "could not be started: Windows error 5") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/script", "plum", "0", "could not be started: Windows error 193") == -1);
}

/** The shell would say this in its own words, or read a name that ends in a dot as another one. */
static void a_link_to_nothing_and_a_name_that_ends_in_a_dot_are_refused(void) {
    static const wchar_t LINK[] = WIDE(SCRATCH_PATH) L"/broken.cmd";
    CHECK(code_or_refusal(SCRATCH_PATH "/other.cmd.", "plum", "0", "could not be started: Windows error 193") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/other.cmd ", "plum", "0", "could not be started: Windows error 193") == -1);
    DeleteFileW(LINK);
    if (!CreateSymbolicLinkW(LINK, L"nowhere.cmd", SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        fprintf(stderr, "a broken link is not tried, since Windows makes none here: error %lu\n", GetLastError());
        return;
    }
    CHECK(code_or_refusal(SCRATCH_PATH "/broken.cmd", "plum", "0", "could not be started: Windows error 2") == -1);
    CHECK(DeleteFileW(LINK));
}

static void an_argument_that_is_no_utf8_is_refused_by_name(void) {
    CHECK(code_or_refusal(GRAFT_PATH, "\xFF", "0", "one of its arguments is no valid UTF-8") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/graft.cmd", "\xFF", "0", "one of its arguments is no valid UTF-8") == -1);
    CHECK(code_or_refusal(SCRATCH_PATH "/other.cmd", "\xFF", "0", "one of its arguments is no valid UTF-8") == -1);
}
#endif

int main(void) {
    a_command_runs_to_its_end();
#if defined(_WIN32)
    what_npm_wrote_is_started_without_the_shell();
    what_the_shell_would_not_find_is_refused_as_any_program();
    a_link_to_nothing_and_a_name_that_ends_in_a_dot_are_refused();
    an_argument_that_is_no_utf8_is_refused_by_name();
#endif
    return check_summary("cli_run_command_test");
}
