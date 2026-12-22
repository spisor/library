#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secret_question.h"

#include <string.h>

#include "allocation.h"
#include "spisor/definition.h"
#include "write_all.h"

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"

#define LONGEST_READ 16384

/** What an end of this process at the question puts back. */
static HANDLE asking_terminal;
static DWORD asking_mode;

static BOOL WINAPI show_typing_again(DWORD event) {
    (void)event;
    SetConsoleMode(asking_terminal, asking_mode);
    return FALSE;
}

static HANDLE open_console(const char *path) {
    wchar_t *wide = spisor_wide_path(path);
    HANDLE console = wide == NULL ? INVALID_HANDLE_VALUE
                                  : CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                NULL, OPEN_EXISTING, 0, NULL);
    spisor_memory_release(wide);
    return console;
}

static void close_console(HANDLE console) {
    if (console != INVALID_HANDLE_VALUE) {
        CloseHandle(console);
    }
}

/** The units of line up to its end, which is a line break or the Ctrl+Z that ends the terminal's input. */
static DWORD line_length(const wchar_t *line, DWORD count) {
    DWORD length = 0;
    while (length < count && line[length] != L'\r' && line[length] != L'\n' && line[length] != 0x1A) {
        length++;
    }
    return length;
}

static char *narrow(const wchar_t *line, DWORD length) {
    int size = length == 0 ? 0 : WideCharToMultiByte(CP_UTF8, 0, line, (int)length, NULL, 0, NULL, NULL);
    char *text = spisor_memory_allocate((size_t)size + 1);
    if (text != NULL) {
        if (size > 0) {
            WideCharToMultiByte(CP_UTF8, 0, line, (int)length, text, size, NULL, NULL);
        }
        text[size] = 0;
    }
    return text;
}

static host_secret_outcome read_hidden(HANDLE input, char **answer) {
    wchar_t *line = spisor_memory_allocate(LONGEST_READ * sizeof *line);
    DWORD count = 0;
    if (line == NULL) {
        return HOST_SECRET_OUT_OF_MEMORY;
    }
    int read = ReadConsoleW(input, line, LONGEST_READ, &count, NULL) != 0;
    DWORD length = line_length(line, count);
    int whole = length < LONGEST_READ;
    *answer = read && whole ? narrow(line, length) : NULL;
    if (!whole) {
        FlushConsoleInputBuffer(input);
    }
    spisor_overwrite(line, LONGEST_READ * sizeof *line);
    spisor_memory_release(line);
    return !read ? HOST_SECRET_NO_TERMINAL
                 : !whole ? HOST_SECRET_TOO_LONG : *answer == NULL ? HOST_SECRET_OUT_OF_MEMORY : HOST_SECRET_GIVEN;
}

static host_secret_outcome ask_on(HANDLE input, HANDLE output, const char *question, char **answer) {
    if (!GetConsoleMode(input, &asking_mode)) {
        return HOST_SECRET_NO_TERMINAL;
    }
    asking_terminal = input;
    SetConsoleCtrlHandler(show_typing_again, TRUE);
    host_secret_outcome outcome = HOST_SECRET_NO_TERMINAL;
    if (SetConsoleMode(input, (asking_mode | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT) & ~(DWORD)ENABLE_ECHO_INPUT) &&
        runtime_write_all(output, question, strlen(question))) {
        outcome = read_hidden(input, answer);
        runtime_write_all(output, "\r\n", 2);
    }
    SetConsoleMode(input, asking_mode);
    SetConsoleCtrlHandler(show_typing_again, FALSE);
    return outcome;
}

host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, char **answer) {
    HANDLE input = open_console(terminal->input);
    HANDLE output = open_console(terminal->output);
    int opened = input != INVALID_HANDLE_VALUE && output != INVALID_HANDLE_VALUE;
    *answer = NULL;
    host_secret_outcome outcome = opened ? ask_on(input, output, question, answer) : HOST_SECRET_NO_TERMINAL;
    close_console(output);
    close_console(input);
    return outcome;
}

#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#define ENDING_SIGNALS 4
#define BACKSPACE 8
#define DELETE 127

static const int ending_signals[ENDING_SIGNALS] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};
static volatile sig_atomic_t ended_by;

static void note_end(int signal_number) {
    ended_by = signal_number;
}

/** What the question changed of this process's signals. */
typedef struct held_signals {
    struct sigaction handled[ENDING_SIGNALS];
    struct sigaction stopped;
    sigset_t mask;
} held_signals;

/** Has each ending signal noted while the question waits, and only then, and Ctrl+Z do nothing. */
static void hold_signals(held_signals *held) {
    struct sigaction action;
    sigset_t blocked;
    memset(&action, 0, sizeof action);
    sigemptyset(&action.sa_mask);
    sigemptyset(&blocked);
    ended_by = 0;
    for (int index = 0; index < ENDING_SIGNALS; index++) {
        sigaddset(&blocked, ending_signals[index]);
    }
    sigprocmask(SIG_BLOCK, &blocked, &held->mask);
    action.sa_handler = note_end;
    for (int index = 0; index < ENDING_SIGNALS; index++) {
        sigaction(ending_signals[index], &action, &held->handled[index]);
    }
    action.sa_handler = SIG_IGN;
    sigaction(SIGTSTP, &action, &held->stopped);
}

static void release_signals(const held_signals *held) {
    for (int index = 0; index < ENDING_SIGNALS; index++) {
        sigaction(ending_signals[index], &held->handled[index], NULL);
    }
    sigaction(SIGTSTP, &held->stopped, NULL);
    sigprocmask(SIG_SETMASK, &held->mask, NULL);
}

/** Reads one key's byte: 1, 0 at the terminal's end or when a signal is to end this process. */
static int read_key(int terminal, const sigset_t *mask, char *byte) {
    while (ended_by == 0) {
        fd_set waiting;
        FD_ZERO(&waiting);
        FD_SET(terminal, &waiting);
        int ready = pselect(terminal + 1, &waiting, NULL, NULL, NULL, mask);
        if (ready < 0 && errno != EINTR) {
            return 0;
        }
        if (ready > 0) {
            return read(terminal, byte, 1) == 1;
        }
    }
    return 0;
}

/** length without the last character, whatever number of bytes UTF-8 gives it. */
static size_t without_last(const char *line, size_t length) {
    while (length > 0 && ((unsigned char)line[length - 1] & 0xC0) == 0x80) {
        length--;
    }
    return length > 0 ? length - 1 : 0;
}

/** Reads the line into line, which holds HOST_LONGEST_SECRET bytes and one more, editing it as settings say. */
static host_secret_outcome read_line(int terminal, const sigset_t *mask, const struct termios *settings, char *line) {
    size_t length = 0;
    char byte = 0;
    int too_long = 0;
    while (read_key(terminal, mask, &byte) && byte != '\n' && byte != '\r') {
        if (byte == (char)settings->c_cc[VEOF]) {
            break;
        }
        if (byte == (char)settings->c_cc[VERASE] || byte == BACKSPACE || byte == DELETE) {
            length = without_last(line, length);
        } else if (byte == (char)settings->c_cc[VKILL]) {
            length = 0;
        } else if (length < HOST_LONGEST_SECRET) {
            line[length++] = byte;
        } else {
            too_long = 1;
        }
    }
    line[length] = 0;
    return too_long ? HOST_SECRET_TOO_LONG : HOST_SECRET_GIVEN;
}

static host_secret_outcome ask_hidden(int input, int output, const char *question, const struct termios *settings,
                                      const sigset_t *mask, char **answer) {
    char *line = spisor_memory_allocate(HOST_LONGEST_SECRET + 1);
    if (line == NULL) {
        return HOST_SECRET_OUT_OF_MEMORY;
    }
    host_secret_outcome outcome = HOST_SECRET_NO_TERMINAL;
    if (runtime_write_all(output, question, strlen(question))) {
        outcome = read_line(input, mask, settings, line);
        runtime_write_all(output, "\n", 1);
    }
    if (outcome == HOST_SECRET_GIVEN) {
        *answer = spisor_memory_allocate(strlen(line) + 1);
        outcome = *answer == NULL ? HOST_SECRET_OUT_OF_MEMORY : outcome;
    }
    if (*answer != NULL) {
        strcpy(*answer, line);
    }
    spisor_overwrite(line, HOST_LONGEST_SECRET + 1);
    spisor_memory_release(line);
    return outcome;
}

static host_secret_outcome ask_on(int input, int output, const char *question, char **answer) {
    struct termios settings;
    held_signals held;
    if (tcgetattr(input, &settings) != 0) {
        return HOST_SECRET_NO_TERMINAL;
    }
    struct termios hidden = settings;
    hidden.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON);
    hidden.c_cc[VMIN] = 1;
    hidden.c_cc[VTIME] = 0;
    hold_signals(&held);
    host_secret_outcome outcome = tcsetattr(input, TCSAFLUSH, &hidden) != 0
                                      ? HOST_SECRET_NO_TERMINAL
                                      : ask_hidden(input, output, question, &settings, &held.mask, answer);
    tcsetattr(input, TCSAFLUSH, &settings);
    release_signals(&held);
    if (ended_by != 0) {
        raise(ended_by);
    }
    return outcome;
}

host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, char **answer) {
    int input = open(terminal->input, O_RDWR | O_CLOEXEC | O_NOCTTY);
    int output = open(terminal->output, O_RDWR | O_CLOEXEC | O_NOCTTY);
    *answer = NULL;
    host_secret_outcome outcome =
        input >= 0 && output >= 0 ? ask_on(input, output, question, answer) : HOST_SECRET_NO_TERMINAL;
    if (output >= 0) {
        close(output);
    }
    if (input >= 0) {
        close(input);
    }
    return outcome;
}

#endif
