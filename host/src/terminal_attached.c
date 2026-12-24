#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "terminal_question.h"

#if defined(HOST_TERMINAL_TEST_HOOK)
#include <stdlib.h>
#include <string.h>
#endif

#if defined(_WIN32)
#include <windows.h>

static int has_output_terminal(void) {
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode);
}

static int has_terminal(void) {
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) && has_output_terminal();
}

static int has_error_terminal(void) {
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode);
}

#else
#include <unistd.h>

static int has_output_terminal(void) {
    return isatty(1);
}

static int has_terminal(void) {
    return isatty(0) && has_output_terminal();
}

static int has_error_terminal(void) {
    return isatty(2);
}

#endif

static int is_forced(void) {
#if defined(HOST_TERMINAL_TEST_HOOK)
    const char *forced = getenv("SPISOR_TEST_TERMINAL_ATTACHED");
    return forced != NULL && strcmp(forced, "1") == 0;
#else
    return 0;
#endif
}

int host_terminal_attached(void) {
    return is_forced() || has_terminal();
}

int host_output_is_terminal(void) {
    return is_forced() || has_output_terminal();
}

int host_error_is_terminal(void) {
    return is_forced() || has_error_terminal();
}
