#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

/**
 * The program of an invented native host: `register_probe register --result <file> ...` writes what PROBE_ANSWER holds
 * to the file, or without it that the application it is for is missing, and ends with 0. With PROBE_PROGRAM it hands
 * the call on to that program, `--program <its own path>` added, so that a test which is its own host's program has
 * only this small file installed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#define MISSING "{\"missing\": {\"message\": \"no Quill was found\", \"fix\": \"install Quill\"}}"
#define MOST_ARGUMENTS 16
#define ARGUMENT_SIZE 2048

#if defined(_WIN32)
/** @implNote _spawnv joins what it is given by blanks, so each argument is quoted here. */
static int hand_on(const char *program, int count, char **arguments) {
    static char quoted[MOST_ARGUMENTS + 1][ARGUMENT_SIZE];
    const char *handed[MOST_ARGUMENTS + 2] = {NULL};
    for (int index = 0; index < count; index++) {
        snprintf(quoted[index], ARGUMENT_SIZE, "\"%s\"", arguments[index]);
        handed[index] = quoted[index];
    }
    return (int)_spawnv(_P_WAIT, program, handed);
}
#else
static int hand_on(const char *program, int count, char **arguments) {
    (void)count;
    execv(program, arguments);
    return 67;
}
#endif

static int hand_on_with_own_path(const char *program, int count, char **arguments) {
    static char option[] = "--program";
    char *handed[MOST_ARGUMENTS + 1] = {NULL};
    if (count + 2 > MOST_ARGUMENTS) {
        return 68;
    }
    memcpy(handed, arguments, (size_t)count * sizeof *handed);
    handed[count] = option;
    handed[count + 1] = arguments[0];
    return hand_on(program, count + 2, handed);
}

int main(int count, char **arguments) {
    if (count < 4 || strcmp(arguments[1], "register") != 0 || strcmp(arguments[2], "--result") != 0) {
        return 64;
    }
    const char *program = getenv("PROBE_PROGRAM");
    if (program != NULL) {
        return hand_on_with_own_path(program, count, arguments);
    }
    const char *answer = getenv("PROBE_ANSWER");
    FILE *result = fopen(arguments[3], "wb");
    if (result == NULL) {
        return 65;
    }
    fputs(answer == NULL ? MISSING : answer, result);
    return fclose(result) == 0 ? 0 : 66;
}
