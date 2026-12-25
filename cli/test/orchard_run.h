#ifndef CLI_TEST_ORCHARD_RUN_H
#define CLI_TEST_ORCHARD_RUN_H

#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <sys/wait.h>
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

#endif
