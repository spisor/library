#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "cli/terminal_look.h"

#include <stdlib.h>
#include <string.h>

#include "cli/terminal_question.h"

#define UNTOLD_WIDTH 80

#if defined(_WIN32)
#include <windows.h>

static size_t told_width(void) {
    CONSOLE_SCREEN_BUFFER_INFO shown;
    return GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &shown) && shown.srWindow.Right >= shown.srWindow.Left
               ? (size_t)(shown.srWindow.Right - shown.srWindow.Left + 1)
               : 0;
}

static int takes_colours(void) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    return GetConsoleMode(output, &mode) && ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 ||
                                             SetConsoleMode(output, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING));
}

#else
#include <sys/ioctl.h>
#include <unistd.h>

static size_t told_width(void) {
    struct winsize size;
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 ? size.ws_col : 0;
}

static int takes_colours(void) {
    return 1;
}

#endif

size_t cli_terminal_width(void) {
    if (!cli_output_is_terminal()) {
        return 0;
    }
    size_t width = told_width();
    return width == 0 ? UNTOLD_WIDTH : width;
}

int cli_shows_colour(void) {
    const char *refused = getenv("NO_COLOR");
    const char *terminal = getenv("TERM");
    return cli_output_is_terminal() && (refused == NULL || refused[0] == 0) &&
           (terminal == NULL || strcmp(terminal, "dumb") != 0) && takes_colours();
}
