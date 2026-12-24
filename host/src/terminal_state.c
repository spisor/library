#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "terminal_state.h"

#include <string.h>

#include "allocation.h"

/** Leaves the second screen, shows the cursor, and ends the marking of what is pasted. */
#define LEAVE_DRAWING "\033[?2004l\033[?1049l\033[?25h"

#if defined(_WIN32)
#include <windows.h>

struct host_terminal_state {
    DWORD input;
    DWORD output;
};

static int read_state(host_terminal_state *state) {
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &state->input) &&
           GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &state->output);
}

static int is_same(const host_terminal_state *left, const host_terminal_state *right) {
    return left->input == right->input;
}

static void put_back(const host_terminal_state *kept) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    SetConsoleMode(output, kept->output | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    WriteConsoleA(output, LEAVE_DRAWING, sizeof LEAVE_DRAWING - 1, &written, NULL);
    SetConsoleMode(output, kept->output);
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), kept->input);
    FlushConsoleInputBuffer(GetStdHandle(STD_INPUT_HANDLE));
}

#else
#include <termios.h>
#include <unistd.h>

#include "write_all.h"

struct host_terminal_state {
    struct termios settings;
};

static int read_state(host_terminal_state *state) {
    return isatty(STDOUT_FILENO) && tcgetattr(STDIN_FILENO, &state->settings) == 0;
}

/** What drawing turns off; the system changes others itself, as a Mac sets PENDIN. */
#define DRAWN_FLAGS ((tcflag_t)(ECHO | ICANON | ISIG | IEXTEN))

static int is_same(const host_terminal_state *left, const host_terminal_state *right) {
    return left->settings.c_iflag == right->settings.c_iflag && left->settings.c_oflag == right->settings.c_oflag &&
           (left->settings.c_lflag & DRAWN_FLAGS) == (right->settings.c_lflag & DRAWN_FLAGS);
}

/** @implNote TCSAFLUSH would first wait until the terminal has read what was written, on a Mac for one that never does. */
static void put_back(const host_terminal_state *kept) {
    runtime_write_all(STDOUT_FILENO, LEAVE_DRAWING, sizeof LEAVE_DRAWING - 1);
    tcflush(STDIN_FILENO, TCIFLUSH);
    tcsetattr(STDIN_FILENO, TCSANOW, &kept->settings);
}
#endif

host_terminal_state *host_keep_terminal(void) {
    host_terminal_state *kept = spisor_memory_allocate_zeroed(1, sizeof *kept);
    if (kept != NULL && !read_state(kept)) {
        spisor_memory_release(kept);
        return NULL;
    }
    return kept;
}

void host_restore_terminal(host_terminal_state *kept) {
    host_terminal_state now;
    memset(&now, 0, sizeof now);
    if (kept != NULL && read_state(&now) && !is_same(kept, &now)) {
        put_back(kept);
    }
    spisor_memory_release(kept);
}
