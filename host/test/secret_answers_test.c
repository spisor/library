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
    expect_secrets(TWO_INPUTS, "\n" SECRET, "{\"key\":\"" SECRET "\"}");
    expect_secrets(TWO_INPUTS, "me", "{\"user\":\"me\"}");
}

/** What the user gives for LABELLED_INPUT, as spisor-host action asks for it. */
static char *key_read(void) {
    cJSON *inputs = cJSON_Parse(LABELLED_INPUT);
    cJSON *refusal = NULL;
    cJSON *secrets = host_read_secrets(inputs, &refusal);
    char *printed = secrets == NULL ? NULL : cJSON_PrintUnformatted(secrets);
    cJSON_Delete(refusal);
    cJSON_Delete(secrets);
    cJSON_Delete(inputs);
    return printed;
}

static void expect_refused(const char *text, size_t length, const char *part) {
    cJSON *inputs = cJSON_Parse(ONE_INPUT);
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

static void refuses_a_standard_input_that_gives_no_text(void) {
    expect_refused("", 0, "standard input gave nothing for the secret key");
    expect_refused("sk-\xFF", 4, "is no UTF-8 text");
    expect_refused("sk-\0x", 5, "is no UTF-8 text");
}

#if defined(_WIN32)
#include <windows.h>

#define IN_CONSOLE_WORD "in-console"

static DWORD WINAPI answer_question(void *context) {
    INPUT_RECORD records[2 * sizeof SECRET];
    DWORD count = 0;
    DWORD written = 0;
    (void)context;
    Sleep(500);
    for (const char *key = SECRET "\r"; *key != 0; key++) {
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
    CHECK(WriteConsoleInputW(console, records, count, &written) && written == count);
    CloseHandle(console);
    return 0;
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

/** Run in a console of its own, which has no window. */
static int asks_in_this_console(void) {
    static char screen[2000];
    DWORD before = input_mode();
    HANDLE typist = CreateThread(NULL, 0, answer_question, NULL, 0, NULL);
    CHECK(SetStdHandle(STD_INPUT_HANDLE, CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL)));
    char *answer = key_read();
    WaitForSingleObject(typist, INFINITE);
    CloseHandle(typist);
    check_text(answer, "{\"key\":\"" SECRET "\"}", "the secret typed");
    read_screen(screen, sizeof screen);
    CHECK(strstr(screen, QUESTION) != NULL && strstr(screen, "sk-") == NULL);
    CHECK((before & ENABLE_ECHO_INPUT) != 0 && input_mode() == before);
    cJSON_free(answer);
    return check_summary("secret_answers_test in a console");
}

static void shows_nothing_of_a_secret_typed_in_a_console(const char *program) {
    char line[2048];
    STARTUPINFOA startup;
    PROCESS_INFORMATION information;
    DWORD code = 1;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    snprintf(line, sizeof line, "\"%s\" " IN_CONSOLE_WORD, program);
    CHECK(CreateProcessA(NULL, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &startup, &information));
    CHECK(WaitForSingleObject(information.hProcess, 30000) == WAIT_OBJECT_0);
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
        host_secret_outcome outcome = host_ask_secret(QUESTION, &terminal, &answer);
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
    expect_hidden_answer("\r", "");
    memset(expected, 'k', LONG_SECRET);
    memcpy(typed, expected, LONG_SECRET);
    typed[LONG_SECRET] = '\r';
    expect_hidden_answer(typed, expected);
    expect_hidden_from(read_in_a_child, SECRET "\r", "{\"key\":\"" SECRET "\"}");
}

static void shows_typing_again_when_a_signal_ends_the_question(void) {
    static char shown[8192];
    static const int signals[] = {SIGINT, SIGTERM, SIGHUP};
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
    CHECK(host_ask_secret(QUESTION, &terminal, &answer) == HOST_SECRET_NO_TERMINAL && answer == NULL);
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
    shows_typing_again_when_a_signal_ends_the_question();
    asks_nothing_without_a_terminal();
#endif
    reads_a_line_for_each_secret_the_last_one_taking_the_rest();
    refuses_a_standard_input_that_gives_no_text();
    return check_summary("secret_answers_test");
}
