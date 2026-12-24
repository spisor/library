#ifndef RUNTIME_TEST_STANDARD_INPUT_H
#define RUNTIME_TEST_STANDARD_INPUT_H

#include "check.h"
#include "secret_pipe.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

/** Has this process read what pipe holds as its standard input, as a child handed it does, and closes pipe. */
static inline void read_from_pipe(runtime_secret_pipe *pipe) {
#if defined(_WIN32)
    CloseHandle(GetStdHandle(STD_INPUT_HANDLE));
    CHECK(SetStdHandle(STD_INPUT_HANDLE, pipe->read_end));
    pipe->read_end = NULL;
#else
    CHECK(dup2(pipe->read_end, STDIN_FILENO) == STDIN_FILENO);
    runtime_close_secret_pipe(pipe);
#endif
}

/** Has this process read secrets_json, an object of texts, as its standard input. */
static inline void hand_over(const char *secrets_json) {
    cJSON *given = cJSON_Parse(secrets_json);
    cJSON *refusal = NULL;
    runtime_secret_pipe pipe;
    CHECK(given != NULL && runtime_open_secret_pipe(given, &pipe, &refusal));
    if (refusal == NULL) {
        read_from_pipe(&pipe);
    }
    cJSON_Delete(refusal);
    cJSON_Delete(given);
}

static inline void hand_over_nothing(void) {
#if defined(_WIN32)
    HANDLE null = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(SetStdHandle(STD_INPUT_HANDLE, null));
#else
    int null = open("/dev/null", O_RDONLY);
    CHECK(dup2(null, STDIN_FILENO) == STDIN_FILENO);
    close(null);
#endif
}

#endif
