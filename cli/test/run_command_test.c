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

/** @file A command in the terminal, also where npm wrote a batch file for it. */

/** Runs command as `graft say <what> "" <code>`; its exit code, or -1 where it was refused. */
static int code_of(const char *command, const char *what, const char *code) {
    const char *words[] = {"say", what, "", code};
    cJSON *arguments = cJSON_CreateStringArray(words, 4);
    cJSON *refusal = NULL;
    int exit_code = -1;
    int has_run = cli_run_command(command, arguments, NULL, NULL, &exit_code, &refusal);
    CHECK(has_run == (refusal == NULL));
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
    return has_run ? exit_code : -1;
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
    CHECK(code_of(SCRATCH_PATH "/other.cmd", "a\nb", "0") == -1);
}
#endif

int main(void) {
    a_command_runs_to_its_end();
#if defined(_WIN32)
    what_npm_wrote_is_started_without_the_shell();
#endif
    return check_summary("cli_run_command_test");
}
