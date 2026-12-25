#ifndef CLI_TEST_ORCHARD_RUN_H
#define CLI_TEST_ORCHARD_RUN_H

#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <fcntl.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "check.h"

#if defined(_WIN32)
#define OUTER_QUOTE "\""
#define open_run(command) _popen(command, "rb")
#else
#define OUTER_QUOTE ""
#define open_run(command) popen(command, "r")
#endif

/** What a run of orchard printed, both streams as they came, and what it exited with. */
typedef struct orchard_run {
    char said[8192];
    int code;
} orchard_run;

/** Takes out the carriage returns a stream of Windows writes before each line break. */
static inline void drop_carriage_returns(char *text) {
    char *kept = text;
    for (const char *at = text; *at != 0; at++) {
        if (*at != '\r') {
            *kept++ = *at;
        }
    }
    *kept = 0;
}

/** Runs orchard with words as a shell takes them, in a pipe, so none of its streams but the input is a terminal. */
static inline orchard_run run_orchard(const char *words) {
    orchard_run run;
    char command[4096];
    snprintf(command, sizeof command, OUTER_QUOTE "\"%s\" %s 2>&1" OUTER_QUOTE, ORCHARD_PATH, words);
    FILE *pipe = open_run(command);
    size_t length = pipe == NULL ? 0 : fread(run.said, 1, sizeof run.said - 1, pipe);
    run.said[length] = 0;
    drop_carriage_returns(run.said);
#if defined(_WIN32)
    run.code = pipe == NULL ? -1 : _pclose(pipe);
#else
    int status = pipe == NULL ? -1 : pclose(pipe);
    run.code = status != -1 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    return run;
}

static inline void expect_run(const char *words, int code, const char *said) {
    orchard_run run = run_orchard(words);
    if (run.code != code || strcmp(run.said, said) != 0) {
        fprintf(stderr, "orchard %s: exited %d, expected %d\n--- said\n%s--- expected\n%s", words, run.code, code, run.said,
                said);
        check_failures++;
    }
}

#if !defined(_WIN32)
/**
 * Runs orchard with words, variable set unless NULL, with its output a terminal of its own that is width columns wide, and
 * expects it to answer done having shown said there.
 */
static inline void expect_run_in_a_terminal(const char *words, const char *variable, unsigned short width,
                                            const char *said) {
    char command[4096];
    char shown[8192];
    size_t length = 0;
    struct winsize size = {24, width, 0, 0};
    snprintf(command, sizeof command, "exec env TERM=xterm %s \"%s\" %s", variable == NULL ? "" : variable, ORCHARD_PATH,
             words);
    int controller = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(controller >= 0 && grantpt(controller) == 0 && unlockpt(controller) == 0);
    int terminal = open(ptsname(controller), O_RDWR | O_NOCTTY);
    CHECK(terminal >= 0 && ioctl(terminal, TIOCSWINSZ, &size) == 0);
    pid_t child = fork();
    if (child == 0) {
        unsetenv("NO_COLOR");
        dup2(terminal, STDOUT_FILENO);
        close(terminal);
        close(controller);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        _exit(127);
    }
    int status = -1;
    CHECK(child > 0 && waitpid(child, &status, 0) == child);
    CHECK(fcntl(controller, F_SETFL, O_NONBLOCK) == 0);
    for (ssize_t got; length < sizeof shown - 1 &&
                      (got = read(controller, shown + length, sizeof shown - 1 - length)) > 0;) {
        length += (size_t)got;
    }
    shown[length] = 0;
    close(terminal);
    close(controller);
    drop_carriage_returns(shown);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    check_text(shown, said, words);
}
#endif

#endif
