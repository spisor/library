#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "cJSON.h"
#include "check.h"
#include "cli/child.h"

/**
 * @file A child that was killed while it drew leaves this program's console as it was and its cursor where it was; one
 * that ends as it should leaves the console as it likes. Run without a word it starts itself in a console without a
 * window, so none of the person's is touched.
 */

#define CURSOR_COLUMN 7
#define CURSOR_ROW 5

static HANDLE open_console(const char *name) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    return CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING,
                       0, NULL);
}

static void write_console(HANDLE output, const char *text) {
    DWORD written = 0;
    CHECK(WriteConsoleA(output, text, (DWORD)strlen(text), &written, NULL));
}

/** Sets the console as a program that draws does, on a second screen with enters_screen, and ends with code. */
static int draw(int enters_screen, int code) {
    HANDLE input = open_console("CONIN$");
    HANDLE output = open_console("CONOUT$");
    DWORD mode = 0;
    GetConsoleMode(output, &mode);
    SetConsoleMode(output, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    SetConsoleMode(input, ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS);
    if (enters_screen) {
        write_console(output, "\033[?1049h\033[2;2H");
    }
    return code;
}

static DWORD input_mode(void) {
    DWORD mode = 0;
    CHECK(GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode));
    return mode;
}

/** Puts the cursor at its place, after an older place was kept, and has draw run as a child with these words. */
static void run_drawing(const char *enters_screen, const char *code) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    char own_path[MAX_PATH];
    COORD kept_before = {1, 1};
    COORD place = {CURSOR_COLUMN, CURSOR_ROW};
    DWORD mode = 0;
    CHECK(GetConsoleMode(output, &mode));
    SetConsoleMode(output, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    SetConsoleCursorPosition(output, kept_before);
    write_console(output, "\033" "7");
    SetConsoleMode(output, mode);
    SetConsoleCursorPosition(output, place);
    GetModuleFileNameA(NULL, own_path, sizeof own_path);
    const char *words[3] = {"draw", enters_screen, code};
    cJSON *arguments = cJSON_CreateStringArray(words, 3);
    cJSON *refusal = NULL;
    int exit_code = -1;
    CHECK(cli_run_child(own_path, arguments, NULL, NULL, NULL, &exit_code, &refusal));
    CHECK(exit_code == atoi(code));
    cJSON_Delete(refusal);
    cJSON_Delete(arguments);
}

static void check_cursor(const char *what) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    CHECK(GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info));
    if (info.dwCursorPosition.X != CURSOR_COLUMN || info.dwCursorPosition.Y != CURSOR_ROW) {
        fprintf(stderr, "%s: the cursor is at %d, %d\n", what, info.dwCursorPosition.X, info.dwCursorPosition.Y);
        check_failures++;
    }
}

static int run_in_console(void) {
    CHECK(SetStdHandle(STD_INPUT_HANDLE, open_console("CONIN$")));
    CHECK(SetStdHandle(STD_OUTPUT_HANDLE, open_console("CONOUT$")));
    DWORD before = input_mode();
    run_drawing("0", "1");
    CHECK(input_mode() == before);
    check_cursor("without a second screen");
    run_drawing("1", "1");
    CHECK(input_mode() == before);
    check_cursor("from a second screen");
    run_drawing("0", "0");
    CHECK(input_mode() != before);
    return check_summary("cli_child_console_test");
}

static int start_in_console(void) {
    char own_path[MAX_PATH];
    char line[MAX_PATH + 32];
    STARTUPINFOA startup;
    PROCESS_INFORMATION information = {NULL, NULL, 0, 0};
    DWORD code = 1;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    GetModuleFileNameA(NULL, own_path, sizeof own_path);
    snprintf(line, sizeof line, "\"%s\" in-console", own_path);
    CHECK(CreateProcessA(own_path, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startup, &information));
    WaitForSingleObject(information.hProcess, INFINITE);
    GetExitCodeProcess(information.hProcess, &code);
    CloseHandle(information.hThread);
    CloseHandle(information.hProcess);
    return (int)code;
}

int main(int count, char **arguments) {
    if (count == 4 && strcmp(arguments[1], "draw") == 0) {
        return draw(atoi(arguments[2]), atoi(arguments[3]));
    }
    return count == 2 && strcmp(arguments[1], "in-console") == 0 ? run_in_console() : start_in_console();
}
