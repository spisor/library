#include <windows.h>

#include <string.h>

#include "allocation.h"
#include "check.h"
#include "cli/terminal_look.h"

/** @file Runs itself in a console of its own, which has no window, since only a console tells where a line breaks. */

#define IN_A_CONSOLE "in-a-console"

static SHORT row_after(HANDLE console, const char *line) {
    DWORD written = 0;
    CONSOLE_SCREEN_BUFFER_INFO shown;
    CHECK(WriteConsoleA(console, line, (DWORD)strlen(line), &written, NULL));
    CHECK(GetConsoleScreenBufferInfo(console, &shown));
    return shown.dwCursorPosition.Y;
}

static void a_line_of_the_whole_width_leaves_no_empty_one(DWORD mode) {
    HANDLE console = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(SetConsoleMode(console, mode) && SetStdHandle(STD_OUTPUT_HANDLE, console));
    size_t width = cli_terminal_width();
    CHECK(width > 1);
    char *line = spisor_memory_allocate_zeroed(width + 2, 1);
    memset(line, 'x', width);
    line[width] = '\n';
    SHORT before = row_after(console, "");
    CHECK(row_after(console, line) == before + 1);
    spisor_memory_release(line);
    CloseHandle(console);
}

static int run_in_a_console(const char *program) {
    char command[1024];
    snprintf(command, sizeof command, "\"%s\" " IN_A_CONSOLE, program);
    STARTUPINFOA startup = {sizeof startup};
    PROCESS_INFORMATION started;
    DWORD code = 1;
    if (CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &started)) {
        WaitForSingleObject(started.hProcess, INFINITE);
        GetExitCodeProcess(started.hProcess, &code);
        CloseHandle(started.hThread);
        CloseHandle(started.hProcess);
    }
    return (int)code;
}

int main(int count, char **arguments) {
    if (count == 1) {
        CHECK(run_in_a_console(arguments[0]) == 0);
        return check_summary("cli_terminal_look_test");
    }
    a_line_of_the_whole_width_leaves_no_empty_one(ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT);
    a_line_of_the_whole_width_leaves_no_empty_one(ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |
                                                  ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    return check_summary("cli_terminal_look_test in a console");
}
