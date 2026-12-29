#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "cli/terminal_state.h"

#include <string.h>

#include "allocation.h"

/** Has the mouse, the focus and what is pasted not told any more, and the keys of the arrows and the pad told as text. */
#define LEAVE_TELLING "\033[?1000l\033[?1002l\033[?1003l\033[?1006l\033[?1004l\033[?2004l\033[?1l\033>"
/** Ends the two protocols that tell each key in full, the first of which each screen keeps for itself. */
#define LEAVE_KEY_PROTOCOLS "\033[<99u\033[>4;0m"
/**
 * Leaves the second screen, shows the cursor and ends its colours. The cursor's place is kept first, since leaving puts
 * back the one kept last, which is an old one where no second screen was entered.
 */
#define LEAVE_SCREEN "\033" "7\033[?1049l\033[?25h\033[0m"
#define LEAVE_DRAWING LEAVE_TELLING LEAVE_KEY_PROTOCOLS LEAVE_SCREEN LEAVE_KEY_PROTOCOLS

#if defined(_WIN32)
#include <windows.h>

struct cli_terminal_state {
    DWORD input;
    DWORD output;
    UINT input_page;
    UINT output_page;
};

static int read_state(cli_terminal_state *state) {
    state->input_page = GetConsoleCP();
    state->output_page = GetConsoleOutputCP();
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &state->input) &&
           GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &state->output);
}

static int is_in_front(void) {
    return 1;
}

static int is_same(const cli_terminal_state *left, const cli_terminal_state *right) {
    return left->input == right->input;
}

/** Puts back what a program may change without drawing, such as `chcp`. */
static void put_pages_back(const cli_terminal_state *kept, const cli_terminal_state *now) {
    if (now->input_page != kept->input_page) {
        SetConsoleCP(kept->input_page);
    }
    if (now->output_page != kept->output_page) {
        SetConsoleOutputCP(kept->output_page);
    }
}

static void put_back(const cli_terminal_state *kept) {
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD written = 0;
    SetConsoleMode(output, kept->output | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    WriteConsoleA(output, LEAVE_DRAWING, sizeof LEAVE_DRAWING - 1, &written, NULL);
    SetConsoleMode(output, kept->output);
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), kept->input);
    FlushConsoleInputBuffer(GetStdHandle(STD_INPUT_HANDLE));
}

#else
#include <errno.h>
#include <signal.h>
#include <termios.h>
#include <unistd.h>

#include "write_all.h"

struct cli_terminal_state {
    struct termios settings;
};

static int read_state(cli_terminal_state *state) {
    return isatty(STDOUT_FILENO) && tcgetattr(STDIN_FILENO, &state->settings) == 0;
}

/**
 * Whether this process has the terminal, or the child had it for a group of its own that is gone. A terminal of another
 * session's is somebody else's, whatever this process may still write to it.
 *
 * @implNote Group 1 is never asked about, since a signal to -1 goes to every process.
 */
static int is_in_front(void) {
    pid_t front = tcgetpgrp(STDIN_FILENO);
    return front == getpgrp() || (front > 1 && kill(-front, 0) != 0 && errno == ESRCH);
}

/** What drawing turns off; the system changes others itself, as a Mac sets PENDIN. */
#define DRAWN_FLAGS ((tcflag_t)(ECHO | ICANON | ISIG | IEXTEN))

static int is_same(const cli_terminal_state *left, const cli_terminal_state *right) {
    return left->settings.c_iflag == right->settings.c_iflag && left->settings.c_oflag == right->settings.c_oflag &&
           (left->settings.c_lflag & DRAWN_FLAGS) == (right->settings.c_lflag & DRAWN_FLAGS);
}

/**
 * @implNote TCSAFLUSH would first wait until the terminal has read what was written, on a Mac for one that never does.
 * SIGTTOU is held back, which would stop this process where the terminal still belongs to the child's group.
 */
static void put_back(const cli_terminal_state *kept) {
    sigset_t held;
    sigset_t before;
    sigemptyset(&held);
    sigaddset(&held, SIGTTOU);
    pthread_sigmask(SIG_BLOCK, &held, &before);
    spisor_write_all(STDOUT_FILENO, LEAVE_DRAWING, sizeof LEAVE_DRAWING - 1);
    tcflush(STDIN_FILENO, TCIFLUSH);
    tcsetattr(STDIN_FILENO, TCSANOW, &kept->settings);
    pthread_sigmask(SIG_SETMASK, &before, NULL);
}

static void put_pages_back(const cli_terminal_state *kept, const cli_terminal_state *now) {
    (void)kept, (void)now;
}
#endif

cli_terminal_state *cli_keep_terminal(void) {
    cli_terminal_state *kept = spisor_memory_allocate_zeroed(1, sizeof *kept);
    if (kept != NULL && !read_state(kept)) {
        spisor_memory_release(kept);
        return NULL;
    }
    return kept;
}

void cli_restore_terminal(cli_terminal_state *kept) {
    cli_terminal_state now;
    memset(&now, 0, sizeof now);
    if (kept != NULL && is_in_front() && read_state(&now)) {
        put_pages_back(kept, &now);
        if (!is_same(kept, &now)) {
            put_back(kept);
        }
    }
    spisor_memory_release(kept);
}

void cli_leave_terminal(cli_terminal_state *kept) {
    spisor_memory_release(kept);
}
