#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "secret_answers.h"
#include "secret_question.h"
#include "spisor/allocation.h"

/**
 * @file
 * How a user gives a secret: from standard input, a line each, and on a real terminal, a console of its own on Windows
 * and a pseudoterminal elsewhere, which must show nothing of it and show typing again afterwards.
 */

#define SECRET "sk-not-a-real-key-0123456789"
#define QUESTION "Key (not shown as you type): "
#define ONE_INPUT "{\"endpoint\":{\"type\":\"text\"},\"key\":{\"type\":\"secret\"}}"
#define OPTIONAL_INPUTS                                                                                               \
    "{\"user\":{\"type\":\"secret\",\"optional\":true},\"key\":{\"type\":\"secret\",\"optional\":true}}"
#define LABELLED_INPUT "{\"key\":{\"type\":\"secret\",\"label\":\"Key\"}}"
#define TWO_INPUTS "{\"user\":{\"type\":\"secret\"},\"endpoint\":{\"type\":\"text\"},\"key\":{\"type\":\"secret\"}}"

static void expect_secrets(const char *inputs_json, const char *text, const char *expected) {
    cJSON *inputs = cJSON_Parse(inputs_json);
    cJSON *refusal = NULL;
    cJSON *secrets = host_secrets_in(inputs, text, strlen(text), &refusal);
    char *printed = secrets == NULL ? NULL : cJSON_PrintUnformatted(secrets);
    check_text(printed, expected, "the secrets of a standard input");
    CHECK(refusal == NULL);
    cJSON_free(printed);
    cJSON_Delete(secrets);
    cJSON_Delete(inputs);
}

static void reads_a_line_for_each_secret_the_last_one_taking_the_rest(void) {
    expect_secrets(ONE_INPUT, SECRET, "{\"key\":\"" SECRET "\"}");
    expect_secrets(ONE_INPUT, SECRET "\n", "{\"key\":\"" SECRET "\"}");
    expect_secrets(ONE_INPUT, "\xEF\xBB\xBF" SECRET "\r\n", "{\"key\":\"" SECRET "\"}");
    expect_secrets(ONE_INPUT, "-----BEGIN-----\nabc\n-----END-----\n", "{\"key\":\"-----BEGIN-----\\nabc\\n-----END-----\"}");
    expect_secrets(ONE_INPUT, " kept as given ", "{\"key\":\" kept as given \"}");
    expect_secrets(TWO_INPUTS, "me\r\n" SECRET "\r\n", "{\"user\":\"me\",\"key\":\"" SECRET "\"}");
    expect_secrets(OPTIONAL_INPUTS, "\n" SECRET, "{\"key\":\"" SECRET "\"}");
    expect_secrets(OPTIONAL_INPUTS, "me", "{\"user\":\"me\"}");
}

/** What the user gives for LABELLED_INPUT, as spisor-host action asks for it. */
static char *key_read(void) {
    cJSON *inputs = cJSON_Parse(LABELLED_INPUT);
    cJSON *refusal = NULL;
    cJSON *secrets = host_read_secrets(inputs, &refusal);
    char *printed = secrets == NULL ? cJSON_PrintUnformatted(refusal) : cJSON_PrintUnformatted(secrets);
    cJSON_Delete(refusal);
    cJSON_Delete(secrets);
    cJSON_Delete(inputs);
    return printed;
}

/**
 * What a user pastes at the question, `later` arriving `pause` milliseconds after `first`, and again after each further
 * pause until it came `pieces` times, and what comes of it: what key_read answers has to hold `expected`, the screen
 * `questions` questions, and the shell gets nothing.
 */
typedef struct pasted_text {
    const char *first;
    unsigned pause;
    const char *later;
    const char *expected;
    int questions;
    int pieces;
} pasted_text;

#define GIVEN "{\"key\":\"" SECRET "\"}"
#define SEVERAL "more than one line was given for the secret key, so none of it was taken"

static const pasted_text pastes[] = {
    {SECRET "\r", 0, "", GIVEN, 1, 1},
    {"\r" SECRET "\r", 0, "", GIVEN, 1, 1},
    {"\r\r" SECRET "\r", 0, "", GIVEN, 1, 1},
    {SECRET "\r\r \r", 0, "", GIVEN, 1, 1},
    {SECRET "\rrun-me\r", 0, "", SEVERAL, 1, 1},
    {SECRET "\rrun-me", 0, "", SEVERAL, 1, 1},
    {SECRET "\r", 100, "run-me\r", SEVERAL, 1, 1},
    {"\r", 900, SECRET "\r", GIVEN, 2, 1},
    {"  \r", 900, SECRET "\r", GIVEN, 2, 1},
    {SECRET "\r", 150, "run-me", SEVERAL, 1, 45},
};
#define PASTE_COUNT (sizeof pastes / sizeof *pastes)

static int count_in(const char *text, const char *part) {
    int count = 0;
    for (const char *at = strstr(text, part); at != NULL; at = strstr(at + strlen(part), part)) {
        count++;
    }
    return count;
}

static void expect_pasted(size_t index, const char *answer, const char *shown) {
    const pasted_text *paste = &pastes[index];
    int hidden = strstr(shown, "sk-") == NULL && strstr(shown, "run-me") == NULL;
    int repeated = strcmp(paste->expected, GIVEN) != 0 && answer != NULL && strstr(answer, "sk-") != NULL;
    if (answer == NULL || strstr(answer, paste->expected) == NULL || repeated || !hidden ||
        count_in(shown, QUESTION) != paste->questions) {
        fprintf(stderr, "paste %d: expected \"%s\" after %d questions, got \"%s\" and the screen \"%s\"\n", (int)index,
                paste->expected, paste->questions, answer == NULL ? "(none)" : answer, shown);
        check_failures++;
    }
}

static void expect_refused_for(const char *inputs_json, const char *text, size_t length, const char *part) {
    cJSON *inputs = cJSON_Parse(inputs_json);
    cJSON *refusal = NULL;
    CHECK(host_secrets_in(inputs, text, length, &refusal) == NULL);
    const char *message = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(refusal, "message"));
    if (message == NULL || strstr(message, part) == NULL || strstr(message, "sk-") != NULL) {
        fprintf(stderr, "refused with \"%s\", which should say \"%s\"\n", message == NULL ? "(none)" : message, part);
        check_failures++;
    }
    cJSON_Delete(refusal);
    cJSON_Delete(inputs);
}

static void expect_refused(const char *text, size_t length, const char *part) {
    expect_refused_for(ONE_INPUT, text, length, part);
}

static void refuses_a_standard_input_that_gives_no_text(void) {
    expect_refused("\n", 1, "standard input gave nothing for the secret key");
    expect_refused(" \t \n", 4, "standard input gave nothing for the secret key");
    expect_refused_for(TWO_INPUTS, "\nkey", 4, "standard input gave nothing for the secret user");
    expect_refused_for(TWO_INPUTS, "me\n", 3, "standard input gave nothing for the secret key");
    expect_refused("", 0, "standard input gave nothing for the secret key");
    expect_refused("sk-\xFF", 4, "is no UTF-8 text");
    expect_refused("sk-\0x", 5, "is no UTF-8 text");
}

#if defined(_WIN32)
#include <windows.h>

#define IN_CONSOLE_WORD "in-console"

static void type_into_console(const char *text) {
    INPUT_RECORD records[4 * sizeof SECRET];
    DWORD count = 0;
    DWORD written = 0;
    for (const char *key = text; *key != 0; key++) {
        for (int down = 1; down >= 0; down--) {
            INPUT_RECORD *record = &records[count++];
            memset(record, 0, sizeof *record);
            record->EventType = KEY_EVENT;
            record->Event.KeyEvent.bKeyDown = down;
            record->Event.KeyEvent.wRepeatCount = 1;
            record->Event.KeyEvent.wVirtualKeyCode = *key == '\r' ? VK_RETURN : 0;
            record->Event.KeyEvent.uChar.UnicodeChar = (WCHAR)*key;
        }
    }
    HANDLE console = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(count == 0 || (WriteConsoleInputW(console, records, count, &written) && written == count));
    CloseHandle(console);
}

static DWORD WINAPI answer_question(void *context) {
    const pasted_text *paste = context;
    Sleep(500);
    type_into_console(paste->first);
    int typed = 0;
    do {
        Sleep(paste->pause);
        type_into_console(paste->later);
    } while (++typed < paste->pieces);
    return 0;
}

/** How many keys typed wait for whoever reads the console next, as the shell does. */
static int keys_left(void) {
    INPUT_RECORD records[256];
    DWORD count = 0;
    int keys = 0;
    HANDLE console = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(PeekConsoleInputW(console, records, 256, &count));
    for (DWORD index = 0; index < count; index++) {
        keys += records[index].EventType == KEY_EVENT && records[index].Event.KeyEvent.bKeyDown;
    }
    CHECK(FlushConsoleInputBuffer(console));
    CloseHandle(console);
    return keys;
}

static void clear_screen(void) {
    DWORD written = 0;
    COORD start = {0, 0};
    HANDLE console = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(FillConsoleOutputCharacterA(console, ' ', 2000, start, &written) && SetConsoleCursorPosition(console, start));
    CloseHandle(console);
}

static DWORD input_mode(void) {
    DWORD mode = 0;
    HANDLE console = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(GetConsoleMode(console, &mode));
    CloseHandle(console);
    return mode;
}

/** The first cells the console shows, NUL-terminated. */
static void read_screen(char *screen, DWORD size) {
    DWORD read = 0;
    COORD start = {0, 0};
    HANDLE console = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                 OPEN_EXISTING, 0, NULL);
    CHECK(ReadConsoleOutputCharacterA(console, screen, size - 1, start, &read));
    screen[read] = 0;
    CloseHandle(console);
}

static void paste_in_this_console(size_t index) {
    static char screen[2000];
    DWORD before = input_mode();
    clear_screen();
    HANDLE typist = CreateThread(NULL, 0, answer_question, (void *)&pastes[index], 0, NULL);
    char *answer = key_read();
    WaitForSingleObject(typist, INFINITE);
    CloseHandle(typist);
    read_screen(screen, sizeof screen);
    expect_pasted(index, answer, screen);
    int left = keys_left();
    if (left != 0) {
        fprintf(stderr, "paste %d: %d keys are left for the shell\n", (int)index, left);
        check_failures++;
    }
    CHECK((before & ENABLE_ECHO_INPUT) != 0 && input_mode() == before);
    cJSON_free(answer);
}

/** Run in a console of its own, which has no window. */
static int asks_in_this_console(void) {
    CHECK(SetStdHandle(STD_INPUT_HANDLE, CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)));
    for (size_t index = 0; index < PASTE_COUNT; index++) {
        paste_in_this_console(index);
    }
    return check_summary("secret_answers_test in a console");
}

static void shows_nothing_of_a_secret_typed_in_a_console(const char *program) {
    char line[2048];
    STARTUPINFOA startup;
    PROCESS_INFORMATION information;
    DWORD code = 1;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    snprintf(line, sizeof line, "\"%s\" " IN_CONSOLE_WORD, program);
    CHECK(CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startup, &information));
    CHECK(WaitForSingleObject(information.hProcess, 60000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(information.hProcess, &code) && code == 0);
    CloseHandle(information.hThread);
    CloseHandle(information.hProcess);
}

#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define LONG_SECRET 20000

typedef struct pseudoterminal {
    int master;
    char path[256];
} pseudoterminal;

static pseudoterminal open_pseudoterminal(void) {
    pseudoterminal opened = {posix_openpt(O_RDWR | O_NOCTTY), ""};
    CHECK(opened.master >= 0 && grantpt(opened.master) == 0 && unlockpt(opened.master) == 0);
    snprintf(opened.path, sizeof opened.path, "%s", ptsname(opened.master));
    return opened;
}

/** Reads what the terminal shows into shown until it holds part or ten seconds passed. */
static void await_shown(int master, char *shown, size_t size, const char *part) {
    size_t length = strlen(shown);
    struct pollfd waiting = {master, POLLIN, 0};
    while (strstr(shown, part) == NULL && length + 1 < size && poll(&waiting, 1, 10000) > 0) {
        ssize_t got = read(master, shown + length, size - 1 - length);
        if (got <= 0) {
            break;
        }
        length += (size_t)got;
        shown[length] = 0;
    }
    CHECK(strstr(shown, part) != NULL);
}

/** The status of a child that asks on the terminal and exits 0 when it was given expected. */
static pid_t ask_in_a_child(const pseudoterminal *opened, const char *expected) {
    pid_t child = fork();
    if (child == 0) {
        char *answer = NULL;
        setsid();
        host_terminal terminal = {opened->path, opened->path};
        host_secret_outcome outcome = host_ask_secret(QUESTION, &terminal, 0, &answer);
        _exit(outcome == HOST_SECRET_GIVEN && strcmp(answer, expected) == 0 ? 0 : 3);
    }
    return child;
}

/** ask_in_a_child of a child whose controlling terminal and standard input the terminal is. */
static pid_t read_in_a_child(const pseudoterminal *opened, const char *expected) {
    pid_t child = fork();
    if (child == 0) {
        setsid();
        int terminal = open(opened->path, O_RDWR);
        ioctl(terminal, TIOCSCTTY, 0);
        dup2(terminal, STDIN_FILENO);
        char *read = key_read();
        _exit(read != NULL && strcmp(read, expected) == 0 ? 0 : 3);
    }
    return child;
}

static void write_whole(int descriptor, const char *text) {
    size_t length = strlen(text);
    while (length > 0) {
        ssize_t wrote = write(descriptor, text, length < 512 ? length : 512);
        CHECK(wrote > 0);
        if (wrote <= 0) {
            return;
        }
        text += wrote;
        length -= (size_t)wrote;
    }
}

static int shows_typing(const pseudoterminal *opened) {
    struct termios settings;
    int terminal = open(opened->path, O_RDWR | O_NOCTTY);
    CHECK(terminal >= 0 && tcgetattr(terminal, &settings) == 0);
    close(terminal);
    return (settings.c_lflag & ECHO) != 0 && (settings.c_lflag & ICANON) != 0;
}

typedef pid_t (*asking_child)(const pseudoterminal *opened, const char *expected);

static void expect_hidden_from(asking_child ask, const char *typed, const char *expected) {
    static char shown[8192];
    pseudoterminal opened = open_pseudoterminal();
    int held = open(opened.path, O_RDWR | O_NOCTTY);
    int status = 0;
    shown[0] = 0;
    CHECK(shows_typing(&opened));
    pid_t child = ask(&opened, expected);
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    CHECK(!shows_typing(&opened));
    write_whole(opened.master, typed);
    await_shown(opened.master, shown, sizeof shown, "\n");
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(strstr(shown, "sk-") == NULL && shows_typing(&opened));
    close(held);
    close(opened.master);
}

static void expect_hidden_answer(const char *typed, const char *expected) {
    expect_hidden_from(ask_in_a_child, typed, expected);
}

static void shows_nothing_of_a_secret_typed_and_takes_corrections_and_long_ones(void) {
    static char typed[LONG_SECRET + 2];
    static char expected[LONG_SECRET + 1];
    expect_hidden_answer(SECRET "\r", SECRET);
    expect_hidden_answer("wrong\x15sk-\xc3\xbc\x7f" "abc\x7f" "d\n", "sk-abd");
    memset(expected, 'k', LONG_SECRET);
    memcpy(typed, expected, LONG_SECRET);
    typed[LONG_SECRET] = '\r';
    expect_hidden_answer(typed, expected);
    expect_hidden_from(read_in_a_child, SECRET "\r", "{\"key\":\"" SECRET "\"}");
}

/** What the terminal shows from now until nothing more came for a second, after what shown holds. */
static void read_rest(int master, char *shown, size_t size) {
    size_t length = strlen(shown);
    struct pollfd waiting = {master, POLLIN, 0};
    while (length + 1 < size && poll(&waiting, 1, 1000) > 0) {
        ssize_t got = read(master, shown + length, size - 1 - length);
        if (got <= 0) {
            break;
        }
        length += (size_t)got;
        shown[length] = 0;
    }
}

/** A child of its own session, asked on opened, that writes what key_read answers to answers. */
static pid_t answering_child(const pseudoterminal *opened, int answers, int ignored_signal) {
    pid_t child = fork();
    if (child == 0) {
        close(opened->master);
        setsid();
        if (ignored_signal != 0) {
            signal(ignored_signal, SIG_IGN);
        }
        int terminal = open(opened->path, O_RDWR);
        ioctl(terminal, TIOCSCTTY, 0);
        dup2(terminal, STDIN_FILENO);
        char *answer = key_read();
        write_whole(answers, answer == NULL ? "(none)" : answer);
        _exit(0);
    }
    return child;
}

static void read_answer(int answers, char *answer, size_t size) {
    ssize_t got = 0;
    size_t length = 0;
    while (length + 1 < size && (got = read(answers, answer + length, size - 1 - length)) > 0) {
        length += (size_t)got;
    }
    answer[length] = 0;
}

/** How many bytes typed wait for whoever reads the terminal next, as the shell does. */
static int bytes_left(int terminal) {
    struct termios settings;
    int waiting = 0;
    CHECK(tcgetattr(terminal, &settings) == 0);
    settings.c_lflag &= ~(tcflag_t)ICANON;
    CHECK(tcsetattr(terminal, TCSANOW, &settings) == 0 && ioctl(terminal, FIONREAD, &waiting) == 0);
    return waiting;
}

static void paste_in_a_terminal(size_t index) {
    static char shown[8192];
    char answer[1024];
    int answers[2];
    int status = 0;
    pseudoterminal opened = open_pseudoterminal();
    int held = open(opened.path, O_RDWR | O_NOCTTY);
    CHECK(pipe(answers) == 0);
    shown[0] = 0;
    pid_t child = answering_child(&opened, answers[1], 0);
    close(answers[1]);
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    write_whole(opened.master, pastes[index].first);
    int typed = 0;
    do {
        usleep(pastes[index].pause * 1000);
        write_whole(opened.master, pastes[index].later);
    } while (++typed < pastes[index].pieces);
    read_answer(answers[0], answer, sizeof answer);
    CHECK(waitpid(child, &status, 0) == child);
    read_rest(opened.master, shown, sizeof shown);
    expect_pasted(index, answer, shown);
    int left = bytes_left(held);
    if (left != 0) {
        fprintf(stderr, "paste %d: %d bytes are left for the shell\n", (int)index, left);
        check_failures++;
    }
    close(answers[0]);
    close(held);
    close(opened.master);
}

static void leaves_nothing_of_a_paste_for_the_shell(void) {
    for (size_t index = 0; index < PASTE_COUNT; index++) {
        paste_in_a_terminal(index);
    }
}

/** What key_read answers once text was typed and, while it ignores signal_number, that signal or a hang-up came. */
static void expect_nothing_taken(const char *text, size_t length, int signal_number, const char *expected) {
    static char shown[8192];
    char answer[1024];
    int answers[2];
    pseudoterminal opened = open_pseudoterminal();
    CHECK(pipe(answers) == 0);
    shown[0] = 0;
    pid_t child = answering_child(&opened, answers[1], signal_number);
    close(answers[1]);
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    CHECK(write(opened.master, text, length) == (ssize_t)length);
    usleep(200000);
    if (signal_number == SIGHUP) {
        close(opened.master);
    } else if (signal_number != 0) {
        CHECK(kill(child, signal_number) == 0);
    }
    read_answer(answers[0], answer, sizeof answer);
    CHECK(waitpid(child, NULL, 0) == child);
    if (strstr(answer, expected) == NULL || strstr(answer, "sk-") != NULL) {
        fprintf(stderr, "signal %d: expected \"%s\", got \"%s\"\n", signal_number, expected, answer);
        check_failures++;
    }
    close(answers[0]);
    if (signal_number != SIGHUP) {
        close(opened.master);
    }
}

static void takes_no_part_of_a_secret(void) {
    expect_nothing_taken("sk-half", 7, SIGHUP, "ended before the secret key was given");
    expect_nothing_taken("sk-half", 7, SIGINT, "ended before the secret key was given");
    expect_nothing_taken("\x04", 1, 0, "ended before the secret key was given");
    expect_nothing_taken("sk-\0half\r", 9, 0, "holds more than text");
    expect_nothing_taken("sk-\xff\r", 5, 0, "holds more than text");
    expect_nothing_taken("\x1b[200~sk-half\x1b[201~\r", 20, 0, "holds more than text");
}

static void shows_typing_again_when_a_signal_ends_the_question(void) {
    static char shown[8192];
    static const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGUSR1, SIGPIPE, SIGALRM};
    for (size_t index = 0; index < sizeof signals / sizeof *signals; index++) {
        pseudoterminal opened = open_pseudoterminal();
        int held = open(opened.path, O_RDWR | O_NOCTTY);
        int status = 0;
        shown[0] = 0;
        pid_t child = ask_in_a_child(&opened, "");
        await_shown(opened.master, shown, sizeof shown, QUESTION);
        CHECK(kill(child, signals[index]) == 0);
        CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == signals[index]);
        CHECK(shows_typing(&opened));
        close(held);
        close(opened.master);
    }
}

static void asks_nothing_without_a_terminal(void) {
    host_terminal terminal = {"/dev/null", "/dev/null"};
    char *answer = NULL;
    CHECK(host_ask_secret(QUESTION, &terminal, 0, &answer) == HOST_SECRET_NO_TERMINAL && answer == NULL);
}

#endif

int main(int count, char **arguments) {
#if defined(_WIN32)
    if (count == 2 && strcmp(arguments[1], IN_CONSOLE_WORD) == 0) {
        return asks_in_this_console();
    }
    shows_nothing_of_a_secret_typed_in_a_console(arguments[0]);
#else
    (void)count;
    (void)arguments;
    shows_nothing_of_a_secret_typed_and_takes_corrections_and_long_ones();
    leaves_nothing_of_a_paste_for_the_shell();
    takes_no_part_of_a_secret();
    shows_typing_again_when_a_signal_ends_the_question();
    asks_nothing_without_a_terminal();
#endif
    reads_a_line_for_each_secret_the_last_one_taking_the_rest();
    refuses_a_standard_input_that_gives_no_text();
    return check_summary("secret_answers_test");
}
