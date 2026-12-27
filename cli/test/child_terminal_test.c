#define _XOPEN_SOURCE 700
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "check.h"

/**
 * @file orchard starting graft (graft.c) in a shell with a terminal of its own, as a person does: the shell has its prompt
 * when graft stops, both go on together, and a graft that is killed leaves the terminal as it was.
 */

#define PATIENT_SECONDS 60
#define GROUP_STOPS 10
#define SHOWN_BYTES 65536

/** A shell in a terminal of its own, what it has shown so far, and how much of that was looked through. */
typedef struct shell_session {
    pid_t shell;
    int controller;
    char shown[SHOWN_BYTES];
    size_t length;
    size_t seen;
} shell_session;

static void become_shell(const char *terminal_name) {
    setsid();
    int terminal = open(terminal_name, O_RDWR);
    ioctl(terminal, TIOCSCTTY, 0);
    dup2(terminal, 0);
    dup2(terminal, 1);
    dup2(terminal, 2);
    setenv("PS1", "$ ", 1);
    setenv("TERM", "dumb", 1);
    unsetenv("ENV");
    execl("/bin/sh", "sh", "-i", (char *)NULL);
    _exit(127);
}

static void open_shell(shell_session *session) {
    memset(session, 0, sizeof *session);
    session->controller = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(session->controller >= 0 && grantpt(session->controller) == 0 && unlockpt(session->controller) == 0);
    const char *name = ptsname(session->controller);
    session->shell = fork();
    if (session->shell == 0) {
        become_shell(name);
    }
    CHECK(session->shell > 0);
}

static void type_line(const shell_session *session, const char *line) {
    CHECK(write(session->controller, line, strlen(line)) == (ssize_t)strlen(line));
    CHECK(write(session->controller, "\n", 1) == 1);
}

/** Waits until the terminal shows text after what was looked through before; what came before it, ended in place. */
static const char *await(shell_session *session, const char *text) {
    time_t deadline = time(NULL) + PATIENT_SECONDS;
    char *from = session->shown + session->seen;
    char *found = NULL;
    size_t length = session->length;
    while ((found = strstr(from, text)) == NULL && time(NULL) < deadline && length < SHOWN_BYTES - 1) {
        struct pollfd waiting = {session->controller, POLLIN, 0};
        if (poll(&waiting, 1, 100) <= 0) {
            continue;
        }
        ssize_t got = read(session->controller, session->shown + length, SHOWN_BYTES - 1 - length);
        if (got <= 0) {
            break;
        }
        length += (size_t)got;
    }
    session->length = length;
    if (found == NULL) {
        fprintf(stderr, "the terminal never showed \"%s\", but:\n%s\n", text, from);
        check_failures++;
        return "";
    }
    session->seen = (size_t)(found - session->shown) + strlen(text);
    *found = 0;
    return from;
}

static void close_shell(shell_session *session) {
    kill(session->shell, SIGKILL);
    close(session->controller);
    waitpid(session->shell, NULL, 0);
}

/** Has the shell say a sum, which is not what was typed, so it is known to have its prompt; what it showed before that. */
static const char *await_prompt(shell_session *session) {
    type_line(session, "echo prompt-$((40+2))-$?");
    return await(session, "prompt-42-");
}

static void gives_the_shell_its_prompt_and_goes_on_with(shell_session *session, const char *word) {
    char line[8192];
    snprintf(line, sizeof line, "'%s' start '%s' %s", ORCHARD_PATH, GRAFT_PATH, word);
    type_line(session, line);
    const char *before = await_prompt(session);
    if (strstr(before, "went-on") != NULL) {
        fprintf(stderr, "%s: went on before it was told to:\n%s\n", word, before);
        check_failures++;
    }
    type_line(session, "fg");
    await(session, "went-on");
    type_line(session, "echo ended-$((40+2))-$?");
    await(session, "ended-42-7");
}

/** The settings a drawing program turns off, as stty names one that is off. */
#define TURNED_OFF "-(echo|icanon|isig|iexten|icrnl|ixon)( |;|$)"

static void puts_the_terminal_back_after(shell_session *session, const char *word, int is_put_back) {
    char line[8192];
    snprintf(line, sizeof line,
             "stty sane; '%s' start '%s' %s; n=$(stty -a | grep -cE -- '" TURNED_OFF
             "'); stty sane; test $n = 0; echo back-$((40+2))-$?",
             ORCHARD_PATH, GRAFT_PATH, word);
    type_line(session, line);
    const char *before = await(session, is_put_back ? "back-42-0" : "back-42-1");
    int is_told = strstr(before, "\033[?1003l") != NULL && strstr(before, "\033[?1049l") != NULL;
    CHECK(is_told == is_put_back);
}

int main(void) {
    static shell_session session;
    open_shell(&session);
    gives_the_shell_its_prompt_and_goes_on_with(&session, "stop-alone");
    for (int turn = 0; turn < GROUP_STOPS && check_failures == 0; turn++) {
        gives_the_shell_its_prompt_and_goes_on_with(&session, "stop-all");
    }
    puts_the_terminal_back_after(&session, "draw-and-die", 1);
    puts_the_terminal_back_after(&session, "take-draw-and-die", 1);
    puts_the_terminal_back_after(&session, "draw", 0);
    close_shell(&session);
    return check_summary("cli_child_terminal_test");
}
