#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "allocation_failure.h"
#include "cJSON.h"
#include "check.h"
#include "cli/npm_shim.h"
#include "scratch_directory.h"
#include "spisor/file.h"
#include "spisor/json_allocation.h"

#define FOLDER RUNTIME_SCRATCH_PATH "/npm-shim"
#define SHIM                                                                                                          \
    "@ECHO off\r\nGOTO start\r\n:find_dp0\r\nSET dp0=%~dp0\r\nEXIT /b\r\n:start\r\nSETLOCAL\r\nCALL :find_dp0\r\n"        \
    "\r\nIF EXIST \"%dp0%\\node.exe\" (\r\n  SET \"_prog=%dp0%\\node.exe\"\r\n) ELSE (\r\n  SET \"_prog=node\"\r\n"        \
    "  SET PATHEXT=%PATHEXT:;.JS;=;%\r\n)\r\n\r\n"                                                                      \
    "endLocal & goto #_undefined_# 2>NUL || title %COMSPEC% & \"%_prog%\"  \"%dp0%\\app.js\" %*\r\n"

static void write_text(const char *path, const char *text) {
    CHECK(spisor_replace_file(path, (const uint8_t *)text, strlen(text)) == SPISOR_OK);
}

/** Whether start runs the interpreter that lies beside the shim. */
static int is_beside(const cJSON *start) {
    const char *executable = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(start, "executable"));
    return executable != NULL && strstr(executable, "npm-shim") != NULL && strstr(executable, "node.exe") != NULL;
}

/** Fails each allocation in turn: the start is the one beside the shim, or none and memory ran out. */
static void starts_the_interpreter_beside_the_shim_or_says_that_memory_ran_out(allocation_failure_mode mode) {
    cJSON *arguments = cJSON_CreateArray();
    cJSON *environment = cJSON_CreateObject();
    int has_failed = 1;
    CHECK(cJSON_AddStringToObject(environment, "PATH", FOLDER "/elsewhere") != NULL);
    for (uint64_t attempt = 1; has_failed && check_failures == 0; attempt++) {
        int out_of_memory = 0;
        int64_t baseline = spisor_memory_live_blocks();
        fail_allocation(mode, attempt);
        cJSON *start = cli_npm_shim_start(FOLDER "/app.cmd", arguments, environment, &out_of_memory);
        has_failed = spisor_memory_failed();
        spisor_memory_fail_at(0);
        if (has_failed ? !(out_of_memory && start == NULL) : !is_beside(start)) {
            fprintf(stderr, "failing allocation %llu%s: another start, or none and no word of the memory\n",
                    (unsigned long long)attempt, allocation_failure_mode_name(mode));
            check_failures++;
        }
        cJSON_Delete(start);
        CHECK(spisor_memory_live_blocks() == baseline);
    }
    cJSON_Delete(environment);
    cJSON_Delete(arguments);
}

int main(void) {
    spisor_json_use_library_allocator();
    start_empty_directory(FOLDER "/elsewhere");
    write_text(FOLDER "/app.cmd", SHIM);
    write_text(FOLDER "/node.exe", "");
    write_text(FOLDER "/elsewhere/node.exe", "");
    in_every_failure_mode(starts_the_interpreter_beside_the_shim_or_says_that_memory_ran_out);
    return check_summary("out_of_memory_npm_shim_test");
}
