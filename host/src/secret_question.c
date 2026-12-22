#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "secret_question.h"

#include <string.h>

#include "action_inputs.h"
#include "allocation.h"
#include "spisor/definition.h"
#include "write_all.h"

/** How long what is pasted may pause and still belong to one paste. */
#define PASTE_PAUSE_MILLISECONDS 300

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

/** line as UTF-8, freed: GIVEN with *answer, NOT_TEXT for a NUL or a lone surrogate in it, or OUT_OF_MEMORY. */
static host_secret_outcome narrow(const wchar_t *line, DWORD length, char **answer) {
    int size = length == 0
                   ? 0
                   : WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, line, (int)length, NULL, 0, NULL, NULL);
    if ((length > 0 && size == 0) || wmemchr(line, 0, length) != NULL) {
        return HOST_SECRET_NOT_TEXT;
    }
    *answer = spisor_memory_allocate((size_t)size + 1);
    if (*answer == NULL) {
        return HOST_SECRET_OUT_OF_MEMORY;
    }
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, line, (int)length, *answer, size, NULL, NULL);
    }
    (*answer)[size] = 0;
    return HOST_SECRET_GIVEN;
}

/** The character record types, 0 for none. A paste types what the keyboard has no key for as an Alt key let go. */
static wchar_t typed_character(const INPUT_RECORD *record) {
    const KEY_EVENT_RECORD *key = &record->Event.KeyEvent;
    int types = record->EventType == KEY_EVENT && (key->bKeyDown || key->wVirtualKeyCode == VK_MENU);
    return types ? key->uChar.UnicodeChar : 0;
}

/**
 * The next character typed, left waiting, once one is there within a pause; 0 when none came.
 *
 * @implNote What waits is looked at even once the pause is over, since on a busy machine this process may have been held
 * up for longer than that while the paste went on.
 */
static wchar_t character_waiting(HANDLE input) {
    ULONGLONG started = GetTickCount64();
    for (;;) {
        INPUT_RECORD record;
        DWORD count = 0;
        ULONGLONG passed = GetTickCount64() - started;
        DWORD left = passed < PASTE_PAUSE_MILLISECONDS ? (DWORD)(PASTE_PAUSE_MILLISECONDS - passed) : 0;
        if (WaitForSingleObject(input, left) != WAIT_OBJECT_0 ||
            !PeekConsoleInputW(input, &record, 1, &count)) {
            return 0;
        }
        wchar_t typed = count == 0 ? 0 : typed_character(&record);
        if (typed != 0) {
            return typed;
        }
        if (count > 0) {
            ReadConsoleInputW(input, &record, 1, &count);
        }
    }
}

/** Drops what is still pasted after the line; whether it was more than line ends and blanks. */
static int drops_more(HANDLE input) {
    int more = 0;
    wchar_t typed;
    while ((typed = character_waiting(input)) != 0) {
        INPUT_RECORD record;
        DWORD count = 0;
        ReadConsoleInputW(input, &record, 1, &count);
        more = more || wcschr(L" \t\r\n", typed) == NULL;
    }
    FlushConsoleInputBuffer(input);
    return more;
}

/** Reads one line into line, which holds LONGEST_READ units, *length its units: GIVEN, ENDED or TOO_LONG. */
static host_secret_outcome read_line(HANDLE input, wchar_t *line, DWORD *length) {
    DWORD count = 0;
    SetLastError(ERROR_SUCCESS);
    int read = ReadConsoleW(input, line, LONGEST_READ, &count, NULL) && GetLastError() != ERROR_OPERATION_ABORTED;
    *length = line_length(line, count);
    if (!read || count == 0 || (*length == 0 && line[0] == 0x1A)) {
        return HOST_SECRET_ENDED;
    }
    if (*length == LONGEST_READ) {
        return HOST_SECRET_TOO_LONG;
    }
    line[*length] = 0;
    return HOST_SECRET_GIVEN;
}

/** Reads the line that answers question, which stands on output, into line as read_line does. */
static host_secret_outcome read_answer(HANDLE input, HANDLE output, const char *question, int optional, wchar_t *line,
                                       DWORD *length) {
    host_secret_outcome outcome;
    while ((outcome = read_line(input, line, length)) == HOST_SECRET_GIVEN &&
           wcsspn(line, L" \t") == *length) {
        if (character_waiting(input) != 0) {
            continue;
        }
        if (optional) {
            break;
        }
        runtime_write_all(output, "\r\n", 2);
        runtime_write_all(output, question, strlen(question));
    }
    return outcome;
}

static host_secret_outcome read_hidden(HANDLE input, HANDLE output, const char *question, int optional, char **answer) {
    wchar_t *line = spisor_memory_allocate(LONGEST_READ * sizeof *line);
    DWORD length = 0;
    if (line == NULL) {
        return HOST_SECRET_OUT_OF_MEMORY;
    }
    host_secret_outcome outcome = read_answer(input, output, question, optional, line, &length);
    if (drops_more(input) && outcome == HOST_SECRET_GIVEN) {
        outcome = HOST_SECRET_SEVERAL_LINES;
    }
    if (outcome == HOST_SECRET_GIVEN) {
        outcome = narrow(line, length, answer);
    }
    spisor_overwrite(line, LONGEST_READ * sizeof *line);
    spisor_memory_release(line);
    return outcome;
}

static host_secret_outcome ask_on(HANDLE input, HANDLE output, const char *question, int optional, char **answer) {
    if (!GetConsoleMode(input, &asking_mode)) {
        return HOST_SECRET_NO_TERMINAL;
    }
    asking_terminal = input;
    SetConsoleCtrlHandler(show_typing_again, TRUE);
    host_secret_outcome outcome = HOST_SECRET_NO_TERMINAL;
    if (SetConsoleMode(input, (asking_mode | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT) & ~(DWORD)ENABLE_ECHO_INPUT) &&
        runtime_write_all(output, question, strlen(question))) {
        outcome = read_hidden(input, output, question, optional, answer);
        runtime_write_all(output, "\r\n", 2);
    }
    SetConsoleMode(input, asking_mode);
    SetConsoleCtrlHandler(show_typing_again, FALSE);
    return outcome;
}

host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, int optional, char **answer) {
    HANDLE input = open_console(terminal->input);
    HANDLE output = open_console(terminal->output);
    int opened = input != INVALID_HANDLE_VALUE && output != INVALID_HANDLE_VALUE;
    *answer = NULL;
    host_secret_outcome outcome = opened ? ask_on(input, output, question, optional, answer) : HOST_SECRET_NO_TERMINAL;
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

#define ENDING_SIGNALS 8
#define BACKSPACE 8
#define DELETE 127

static const int ending_signals[ENDING_SIGNALS] = {SIGINT,  SIGTERM, SIGHUP,  SIGQUIT,
                                                    SIGPIPE, SIGALRM, SIGUSR1, SIGUSR2};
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

typedef enum key_wait { KEY_WAITS, NO_KEY, TERMINAL_ENDED } key_wait;

/** Waits for a key, for pause when that is not NULL; TERMINAL_ENDED also when a signal is to end this process. */
static key_wait await_key(int terminal, const sigset_t *mask, const struct timespec *pause) {
    while (ended_by == 0) {
        fd_set waiting;
        FD_ZERO(&waiting);
        FD_SET(terminal, &waiting);
        int ready = pselect(terminal + 1, &waiting, NULL, NULL, pause, mask);
        if (ready >= 0) {
            return ready > 0 ? KEY_WAITS : NO_KEY;
        }
        if (errno != EINTR) {
            return TERMINAL_ENDED;
        }
    }
    return TERMINAL_ENDED;
}

/** Reads one key's byte, waiting as await_key does; TERMINAL_ENDED also at the terminal's end. */
static key_wait read_key(int terminal, const sigset_t *mask, const struct timespec *pause, char *byte) {
    key_wait waited = await_key(terminal, mask, pause);
    return waited == KEY_WAITS && read(terminal, byte, 1) != 1 ? TERMINAL_ENDED : waited;
}

static const struct timespec paste_pause = {PASTE_PAUSE_MILLISECONDS / 1000,
                                            PASTE_PAUSE_MILLISECONDS % 1000 * 1000000L};

/** Drops what is still pasted after the line; whether it was more than line ends and blanks. */
static int drops_more(int terminal, const sigset_t *mask) {
    int more = 0;
    char byte = 0;
    while (read_key(terminal, mask, &paste_pause, &byte) == KEY_WAITS) {
        more = more || (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n');
    }
    return more;
}

/** length without the last character, whatever number of bytes UTF-8 gives it. */
static size_t without_last(const char *line, size_t length) {
    while (length > 0 && ((unsigned char)line[length - 1] & 0xC0) == 0x80) {
        length--;
    }
    return length > 0 ? length - 1 : 0;
}

/** Reads one line into line, which holds HOST_LONGEST_SECRET bytes and one more, editing it as settings say. */
static host_secret_outcome read_line(int terminal, const sigset_t *mask, const struct termios *settings, char *line) {
    size_t length = 0;
    char byte = 0;
    host_secret_outcome outcome = HOST_SECRET_GIVEN;
    for (;;) {
        if (read_key(terminal, mask, NULL, &byte) != KEY_WAITS) {
            return HOST_SECRET_ENDED;
        }
        if (byte == '\n' || byte == '\r') {
            break;
        }
        if (byte == 0) {
            outcome = HOST_SECRET_NOT_TEXT;
        } else if (byte == (char)settings->c_cc[VEOF]) {
            outcome = length == 0 ? HOST_SECRET_ENDED : outcome;
            break;
        } else if (byte == (char)settings->c_cc[VERASE] || byte == BACKSPACE || byte == DELETE) {
            length = without_last(line, length);
        } else if (byte == (char)settings->c_cc[VKILL]) {
            length = 0;
        } else if ((unsigned char)byte < ' ' && byte != '\t') {
            outcome = HOST_SECRET_NOT_TEXT;
        } else if (length < HOST_LONGEST_SECRET) {
            line[length++] = byte;
        } else {
            outcome = HOST_SECRET_TOO_LONG;
        }
    }
    line[length] = 0;
    return outcome;
}

/** What one question is asked with, `settings` those the terminal has while nothing is asked. */
typedef struct asked_question {
    int input;
    int output;
    const char *question;
    int optional;
    const struct termios *settings;
    const sigset_t *mask;
} asked_question;

/** Reads the line that answers the question, which stands on its output, into line as read_line does. */
static host_secret_outcome read_answer(const asked_question *asked, char *line) {
    host_secret_outcome outcome;
    while ((outcome = read_line(asked->input, asked->mask, asked->settings, line)) == HOST_SECRET_GIVEN &&
           runtime_is_blank(line)) {
        if (await_key(asked->input, asked->mask, &paste_pause) == KEY_WAITS) {
            continue;
        }
        if (asked->optional) {
            break;
        }
        runtime_write_all(asked->output, "\n", 1);
        runtime_write_all(asked->output, asked->question, strlen(asked->question));
    }
    return outcome;
}

static host_secret_outcome ask_hidden(const asked_question *asked, char **answer) {
    char *line = spisor_memory_allocate(HOST_LONGEST_SECRET + 1);
    if (line == NULL) {
        return HOST_SECRET_OUT_OF_MEMORY;
    }
    host_secret_outcome outcome = HOST_SECRET_NO_TERMINAL;
    if (runtime_write_all(asked->output, asked->question, strlen(asked->question))) {
        outcome = read_answer(asked, line);
        int more = drops_more(asked->input, asked->mask);
        outcome = ended_by != 0                          ? HOST_SECRET_ENDED
                  : more && outcome == HOST_SECRET_GIVEN ? HOST_SECRET_SEVERAL_LINES
                                                         : outcome;
        runtime_write_all(asked->output, "\n", 1);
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

/**
 * Gives the terminal settings and drops what was typed and not read; 0 when it takes none.
 *
 * @implNote Not TCSAFLUSH, which waits until all output was shown: on macOS for as long as nobody reads it (`ttywait`
 * in xnu's bsd/kern/tty.c), and with the ending signals blocked nothing would end that.
 */
static int set_terminal(int terminal, const struct termios *settings) {
    return tcsetattr(terminal, TCSANOW, settings) == 0 && tcflush(terminal, TCIFLUSH) == 0;
}

/**
 * Asks with the terminal's settings changed for the question alone.
 *
 * @implNote Without IXON, since a Ctrl+S would stop the output this writes and waits for, with the ending signals
 * blocked.
 */
static host_secret_outcome ask_on(int input, int output, const char *question, int optional, char **answer) {
    struct termios settings;
    held_signals held;
    if (tcgetattr(input, &settings) != 0) {
        return HOST_SECRET_NO_TERMINAL;
    }
    struct termios hidden = settings;
    hidden.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON);
    hidden.c_iflag &= ~(tcflag_t)IXON;
    hidden.c_cc[VMIN] = 1;
    hidden.c_cc[VTIME] = 0;
    hold_signals(&held);
    asked_question asked = {input, output, question, optional, &settings, &held.mask};
    host_secret_outcome outcome = set_terminal(input, &hidden) ? ask_hidden(&asked, answer) : HOST_SECRET_NO_TERMINAL;
    set_terminal(input, &settings);
    release_signals(&held);
    if (ended_by != 0) {
        raise(ended_by);
    }
    return outcome;
}

host_secret_outcome host_ask_secret(const char *question, const host_terminal *terminal, int optional, char **answer) {
    int input = open(terminal->input, O_RDWR | O_CLOEXEC | O_NOCTTY);
    int output = open(terminal->output, O_RDWR | O_CLOEXEC | O_NOCTTY);
    *answer = NULL;
    host_secret_outcome outcome =
        input >= 0 && output >= 0 ? ask_on(input, output, question, optional, answer) : HOST_SECRET_NO_TERMINAL;
    if (output >= 0) {
        close(output);
    }
    if (input >= 0) {
        close(input);
    }
    return outcome;
}

#endif
