#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "pause.h"
#include "program/secret_answers.h"
#include "cli/secret_question.h"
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
    cJSON *secrets = program_secrets_in(inputs, text, strlen(text), &refusal);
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
    cJSON *secrets = program_read_secrets(inputs, &refusal);
    char *printed = secrets == NULL ? cJSON_PrintUnformatted(refusal) : cJSON_PrintUnformatted(secrets);
    cJSON_Delete(refusal);
    cJSON_Delete(secrets);
    cJSON_Delete(inputs);
    return printed;
}

/**
 * What a user pastes at the question, `later` once the second question stands when `questions` is 2, else arriving
 * `pause` milliseconds after `first`, and again after each further pause until it came `pieces` times, and what comes
 * of it: what key_read answers has to hold `expected`, the screen `questions` questions, and the shell gets nothing.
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
    {"\r", 0, SECRET "\r", GIVEN, 2, 1},
    {"  \r", 0, SECRET "\r", GIVEN, 2, 1},
    {SECRET "\r", 150, "run-me", SEVERAL, 1, 45},
};
#define PASTE_COUNT (sizeof pastes / sizeof *pastes)

/** The longest pause that is surely part of a paste, which the question ends after one of 300 ms. */
#define LONGEST_SURE_PAUSE 250
#define MOST_TRIES 4
/** How long a question may take to be shown. */
#define SHOWN_MILLISECONDS 10000
/** What a test exits with that could not try a case, which CTest lists as skipped. */
#define NOT_TRIED 77

typedef enum case_outcome { CASE_RAN, CASE_PAUSED_TOO_LONG } case_outcome;

static int untried_cases;

#if defined(_WIN32)
static double milliseconds_now(void) {
    return (double)GetTickCount64();
}
#else
#include "monotonic_clock.h"

static double milliseconds_now(void) {
    return spisor_monotonic_milliseconds();
}
#endif

/** How a terminal is typed into, and how it is waited for until it shows a number of questions. */
typedef struct typed_terminal {
    void (*type)(int terminal, const char *text);
    void (*await_questions)(int terminal, int count);
    int terminal;
} typed_terminal;

/**
 * Types paste into typed once it shows the question. CASE_PAUSED_TOO_LONG when a pause meant to be part of it lasted so
 * long, on a busy machine, that the question may rightly have ended it: whatever comes of that paste says nothing.
 */
static case_outcome type_paste(const pasted_text *paste, const typed_terminal *typed) {
    int is_one_paste = paste->later[0] != 0 && paste->questions == 1;
    typed->await_questions(typed->terminal, 1);
    double before = milliseconds_now();
    typed->type(typed->terminal, paste->first);
    if (paste->questions == 2) {
        typed->await_questions(typed->terminal, 2);
    }
    for (int piece = 0; piece < paste->pieces; piece++) {
        runtime_pause_milliseconds((long)paste->pause);
        double next = milliseconds_now();
        typed->type(typed->terminal, paste->later);
        if (is_one_paste && milliseconds_now() - before > LONGEST_SURE_PAUSE) {
            return CASE_PAUSED_TOO_LONG;
        }
        before = next;
    }
    return CASE_RAN;
}

/** Says that the case paused too long, and whether it is tried again; when not, it counts as untried. */
static int is_tried_again(const char *name, size_t index, int tries) {
    int again = tries < MOST_TRIES;
    fprintf(stderr, "case %s %d paused longer than %d ms by itself, so its result does not count: %s\n", name,
            (int)index, LONGEST_SURE_PAUSE, again ? "tried again" : "not tried any more");
    untried_cases += !again;
    return again;
}

/** What the suite exits with: a failure before a case that could not be tried. */
static int summary(const char *suite) {
    int failed = check_summary(suite);
    return failed == 0 && untried_cases > 0 ? NOT_TRIED : failed;
}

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
    CHECK(program_secrets_in(inputs, text, length, &refusal) == NULL);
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

static void type_into_console(int terminal, const char *text) {
    INPUT_RECORD records[4 * sizeof SECRET];
    DWORD count = 0;
    DWORD written = 0;
    (void)terminal;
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

static void await_questions_in_console(int terminal, int count) {
    static char screen[2000];
    double started = milliseconds_now();
    (void)terminal;
    do {
        Sleep(10);
        read_screen(screen, sizeof screen);
    } while (count_in(screen, QUESTION) < count && milliseconds_now() - started < SHOWN_MILLISECONDS);
    CHECK(count_in(screen, QUESTION) >= count);
}

static DWORD WINAPI answer_question(void *context) {
    typed_terminal typed = {type_into_console, await_questions_in_console, 0};
    return (DWORD)type_paste(context, &typed);
}

static case_outcome paste_in_this_console(size_t index) {
    static char screen[2000];
    int failures_before = check_failures;
    DWORD outcome = CASE_RAN;
    DWORD before = input_mode();
    clear_screen();
    HANDLE typist = CreateThread(NULL, 0, answer_question, (void *)&pastes[index], 0, NULL);
    char *answer = key_read();
    WaitForSingleObject(typist, INFINITE);
    CHECK(GetExitCodeThread(typist, &outcome));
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
    if (outcome == CASE_PAUSED_TOO_LONG) {
        check_failures = failures_before;
    }
    return (case_outcome)outcome;
}

/** Run in a console of its own, which has no window. */
static int asks_in_this_console(void) {
    CHECK(SetStdHandle(STD_INPUT_HANDLE, CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)));
    for (size_t index = 0; index < PASTE_COUNT; index++) {
        int tries = 1;
        while (paste_in_this_console(index) == CASE_PAUSED_TOO_LONG && is_tried_again("paste", index, tries)) {
            tries++;
        }
    }
    return summary("secret_answers_test in a console");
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
    CHECK(WaitForSingleObject(information.hProcess, 240000) == WAIT_OBJECT_0);
    CHECK(GetExitCodeProcess(information.hProcess, &code) && (code == 0 || code == NOT_TRIED));
    untried_cases += code == NOT_TRIED;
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
#define CASE_SECONDS 40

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

/** Forks a child that holds no master side, so that closing the parent's hangs the terminal up, and no failure yet. */
static pid_t fork_beside(const pseudoterminal *opened) {
    pid_t child = fork();
    if (child == 0) {
        close(opened->master);
        check_failures = 0;
    }
    return child;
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
    pid_t child = fork_beside(opened);
    if (child == 0) {
        char *answer = NULL;
        setsid();
        cli_terminal terminal = {opened->path, opened->path};
        cli_secret_outcome outcome = cli_ask_secret(QUESTION, &terminal, 0, &answer);
        _exit(outcome == CLI_SECRET_GIVEN && strcmp(answer, expected) == 0 ? 0 : 3);
    }
    return child;
}

/** ask_in_a_child of a child whose controlling terminal and standard input the terminal is. */
static pid_t read_in_a_child(const pseudoterminal *opened, const char *expected) {
    pid_t child = fork_beside(opened);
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

/** Adds to shown what the terminal shows within wait milliseconds; 0 when nothing came or can come. */
static int read_shown(int master, char *shown, size_t size, int wait) {
    size_t length = strlen(shown);
    struct pollfd waiting = {master, POLLIN, 0};
    if (length + 1 >= size || poll(&waiting, 1, wait) <= 0) {
        return 0;
    }
    ssize_t got = read(master, shown + length, size - 1 - length);
    shown[length + (got > 0 ? (size_t)got : 0)] = 0;
    return got > 0;
}

/**
 * The status child ends with, what the terminal shows until then added to shown.
 *
 * @implNote Reads on while it waits, as a terminal does: on macOS a session leader ends only once its terminal's output
 * was read (`ttywait` in xnu's bsd/kern/kern_exit.c).
 */
static int await_end(pid_t child, int master, char *shown, size_t size) {
    int status = 0;
    pid_t ended;
    while ((ended = waitpid(child, &status, WNOHANG)) == 0) {
        if (!read_shown(master, shown, size, 10)) {
            usleep(10000);
        }
    }
    CHECK(ended == child);
    return status;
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
    shown[0] = 0;
    CHECK(shows_typing(&opened));
    pid_t child = ask(&opened, expected);
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    CHECK(!shows_typing(&opened));
    write_whole(opened.master, typed);
    int status = await_end(child, opened.master, shown, sizeof shown);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(strstr(shown, "sk-") == NULL && shows_typing(&opened));
    close(held);
    close(opened.master);
}

static void hides_a_typed_secret(size_t index) {
    static const char *const typed[][2] = {{SECRET "\r", SECRET},
                                           {"wrong\x15sk-\xc3\xbc\x7f" "abc\x7f" "d\n", "sk-abd"}};
    expect_hidden_from(ask_in_a_child, typed[index][0], typed[index][1]);
}

static void hides_a_long_secret(size_t index) {
    static char typed[LONG_SECRET + 2];
    static char expected[LONG_SECRET + 1];
    (void)index;
    memset(expected, 'k', LONG_SECRET);
    memcpy(typed, expected, LONG_SECRET);
    typed[LONG_SECRET] = '\r';
    expect_hidden_from(ask_in_a_child, typed, expected);
}

static void hides_a_secret_read_from_the_controlling_terminal(size_t index) {
    (void)index;
    expect_hidden_from(read_in_a_child, SECRET "\r", "{\"key\":\"" SECRET "\"}");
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

/** Has a child of its own write what key_read answers to answers, and waits for it, as a shell does. */
static void run_question(int answers) {
    pid_t asker = fork();
    if (asker == 0) {
        char *answer = key_read();
        write_whole(answers, answer == NULL ? "(none)" : answer);
        _exit(0);
    }
    close(answers);
    CHECK(waitpid(asker, NULL, 0) == asker);
}

/**
 * A shell whose controlling terminal is opened, running a command that writes what key_read answers to answers. It
 * exits 0 when nothing typed was left for it, which it looks at unless it ignores ignored_signal, not 0.
 */
static pid_t shell_asking(const pseudoterminal *opened, int answers, int ignored_signal) {
    pid_t child = fork_beside(opened);
    if (child == 0) {
        setsid();
        if (ignored_signal != 0) {
            signal(ignored_signal, SIG_IGN);
        }
        int terminal = open(opened->path, O_RDWR);
        ioctl(terminal, TIOCSCTTY, 0);
        dup2(terminal, STDIN_FILENO);
        run_question(answers);
        usleep(400000);
        int left = ignored_signal == 0 ? bytes_left(terminal) : 0;
        if (left != 0) {
            fprintf(stderr, "%d bytes are left for the shell\n", left);
        }
        _exit(left == 0 && check_failures == 0 ? 0 : 3);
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

/** What came of the paste typed in this process, and what its terminal showed. */
static case_outcome paste_outcome = CASE_RAN;
static char paste_shown[8192];

static void await_questions_shown(int master, int count) {
    double started = milliseconds_now();
    while (count_in(paste_shown, QUESTION) < count && milliseconds_now() - started < SHOWN_MILLISECONDS) {
        if (!read_shown(master, paste_shown, sizeof paste_shown, 10)) {
            usleep(10000);
        }
    }
    CHECK(count_in(paste_shown, QUESTION) >= count);
}

static void leaves_nothing_of_a_paste_for_the_shell(size_t index) {
    char answer[1024];
    int answers[2];
    pseudoterminal opened = open_pseudoterminal();
    CHECK(pipe(answers) == 0);
    pid_t child = shell_asking(&opened, answers[1], 0);
    close(answers[1]);
    typed_terminal typed = {write_whole, await_questions_shown, opened.master};
    paste_outcome = type_paste(&pastes[index], &typed);
    int status = await_end(child, opened.master, paste_shown, sizeof paste_shown);
    read_answer(answers[0], answer, sizeof answer);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    expect_pasted(index, answer, paste_shown);
    close(answers[0]);
    close(opened.master);
}

/** Text typed, then the hang-up or signal the command ignores, 0 for none, of all of which nothing is taken. */
typedef struct refused_typing {
    const char *text;
    size_t length;
    int signal_number;
    const char *expected;
} refused_typing;

#define ENDED "ended before the secret key was given"
#define NO_TEXT "holds more than text"

static const refused_typing refused_typings[] = {
    {"sk-half", 7, SIGHUP, ENDED},   {"sk-half", 7, SIGINT, ENDED},
    {"\x04", 1, 0, ENDED},           {"sk-\0half\r", 9, 0, NO_TEXT},
    {"sk-\xff\r", 5, 0, NO_TEXT},    {"\x1b[200~sk-half\x1b[201~\r", 20, 0, NO_TEXT},
    {"sk-\x13half\r", 9, 0, NO_TEXT},
};
#define REFUSED_COUNT (sizeof refused_typings / sizeof *refused_typings)

static void takes_no_part_of_a_secret(size_t index) {
    static char shown[8192];
    const refused_typing *typing = &refused_typings[index];
    char answer[1024];
    int answers[2];
    pseudoterminal opened = open_pseudoterminal();
    CHECK(pipe(answers) == 0);
    shown[0] = 0;
    pid_t child = shell_asking(&opened, answers[1], typing->signal_number);
    close(answers[1]);
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    CHECK(write(opened.master, typing->text, typing->length) == (ssize_t)typing->length);
    usleep(200000);
    if (typing->signal_number == SIGHUP) {
        close(opened.master);
        CHECK(waitpid(child, NULL, 0) == child);
    } else {
        CHECK(typing->signal_number == 0 || kill(-child, typing->signal_number) == 0);
        int status = await_end(child, opened.master, shown, sizeof shown);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        close(opened.master);
    }
    read_answer(answers[0], answer, sizeof answer);
    if (strstr(answer, typing->expected) == NULL || strstr(answer, "sk-") != NULL) {
        fprintf(stderr, "expected \"%s\", got \"%s\"\n", typing->expected, answer);
        check_failures++;
    }
    close(answers[0]);
}

static const int ending_signals[] = {SIGINT, SIGTERM, SIGHUP, SIGUSR1, SIGPIPE, SIGALRM};
#define ENDING_COUNT (sizeof ending_signals / sizeof *ending_signals)

/** Reads nothing of what the terminal shows once the signal was sent, so the question may not wait for that. */
static void shows_typing_again_when_a_signal_ends_the_question(size_t index) {
    static char shown[8192];
    pseudoterminal opened = open_pseudoterminal();
    int held = open(opened.path, O_RDWR | O_NOCTTY);
    int status = 0;
    shown[0] = 0;
    pid_t child = ask_in_a_child(&opened, "");
    await_shown(opened.master, shown, sizeof shown, QUESTION);
    CHECK(kill(child, ending_signals[index]) == 0);
    CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == ending_signals[index]);
    CHECK(shows_typing(&opened));
    close(held);
    close(opened.master);
}

static void asks_nothing_without_a_terminal(size_t index) {
    (void)index;
    cli_terminal terminal = {"/dev/null", "/dev/null"};
    char *answer = NULL;
    CHECK(cli_ask_secret(QUESTION, &terminal, 0, &answer) == CLI_SECRET_NO_TERMINAL && answer == NULL);
}

/** Waits CASE_SECONDS for the process of a case; whether it ended by itself with status. */
static int ends_in_time(pid_t process, int *status) {
    double started = milliseconds_now();
    while (milliseconds_now() - started < CASE_SECONDS * 1000.0) {
        if (waitpid(process, status, WNOHANG) == process) {
            return 1;
        }
        usleep(10000);
    }
    kill(process, SIGKILL);
    waitpid(process, status, 0);
    return 0;
}

/** Runs case index of test in a process of its own, ended when it takes longer than CASE_SECONDS, which hangs up. */
static case_outcome run_case(const char *name, void (*test)(size_t index), size_t index) {
    int status = 0;
    fprintf(stderr, "case %s %d\n", name, (int)index);
    fflush(NULL);
    pid_t process = fork();
    if (process == 0) {
        check_failures = 0;
        test(index);
        exit(paste_outcome == CASE_PAUSED_TOO_LONG ? NOT_TRIED : check_failures == 0 ? 0 : 3);
    }
    int ended = ends_in_time(process, &status);
    if (ended && WIFEXITED(status) && WEXITSTATUS(status) == NOT_TRIED) {
        return CASE_PAUSED_TOO_LONG;
    }
    if (!ended) {
        fprintf(stderr, "case %s %d did not end within %d seconds\n", name, (int)index, CASE_SECONDS);
        check_failures++;
    } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "case %s %d failed\n", name, (int)index);
        check_failures++;
    }
    return CASE_RAN;
}

static void run_cases(const char *name, void (*test)(size_t index), size_t count) {
    for (size_t index = 0; index < count; index++) {
        int tries = 1;
        while (run_case(name, test, index) == CASE_PAUSED_TOO_LONG && is_tried_again(name, index, tries)) {
            tries++;
        }
    }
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
    run_cases("typed", hides_a_typed_secret, 2);
    run_cases("long", hides_a_long_secret, 1);
    run_cases("controlling terminal", hides_a_secret_read_from_the_controlling_terminal, 1);
    run_cases("paste", leaves_nothing_of_a_paste_for_the_shell, PASTE_COUNT);
    run_cases("signal", shows_typing_again_when_a_signal_ends_the_question, ENDING_COUNT);
    run_cases("refused", takes_no_part_of_a_secret, REFUSED_COUNT);
    run_cases("no terminal", asks_nothing_without_a_terminal, 1);
#endif
    reads_a_line_for_each_secret_the_last_one_taking_the_rest();
    refuses_a_standard_input_that_gives_no_text();
    return summary("secret_answers_test");
}
