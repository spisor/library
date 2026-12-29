#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#endif

/**
 * @file
 * A stand-in for an application that answers a command as the files in the folder TOLD_APPLICATION_FOLDER say, called after
 * its words with a dash between, such as `trees-list`: `<name>.out` and `<name>.err` are what it says, `<name>.code` its
 * exit code and `<name>.hang` has it write `<name>.started` and stay until there is a `<name>.go`. Each call is a line of
 * `calls`.
 */

#define LONGEST_STAY_SECONDS 60
#define LONGEST_PATH 4096
#define LONGEST_CALL 65536
#define UNREADABLE_EXIT_CODE 97

static void path_of(char *path, const char *name, const char *ending) {
    const char *folder = getenv("TOLD_APPLICATION_FOLDER");
    snprintf(path, LONGEST_PATH, "%s/%s%s", folder == NULL ? "." : folder, name, ending);
}

static FILE *open_answer(const char *name, const char *ending, const char *mode) {
    char path[LONGEST_PATH];
    path_of(path, name, ending);
    return fopen(path, mode);
}

/** Ends the call where a part of its answer is there but cannot be opened, which would pass for an answer without it. */
static FILE *open_part(const char *name, const char *ending) {
    errno = 0;
    FILE *file = open_answer(name, ending, "rb");
    if (file == NULL && errno != ENOENT) {
        fprintf(stderr, "the stand-in cannot open %s%s: %s\n", name, ending, strerror(errno));
        exit(UNREADABLE_EXIT_CODE);
    }
    return file;
}

static void copy_to(const char *name, const char *ending, FILE *to) {
    char bytes[4096];
    size_t read;
    FILE *from = open_part(name, ending);
    while (from != NULL && (read = fread(bytes, 1, sizeof bytes, from)) > 0) {
        fwrite(bytes, 1, read, to);
    }
    if (from != NULL) {
        fclose(from);
    }
}

static int was_open(FILE *file) {
    if (file != NULL) {
        fclose(file);
    }
    return file != NULL;
}

static void wait_a_little(void) {
#if defined(_WIN32)
    Sleep(10);
#else
    nanosleep(&(struct timespec){.tv_nsec = 10000000}, NULL);
#endif
}

static void stay_when_told(const char *name) {
    if (!was_open(open_part(name, ".hang"))) {
        return;
    }
    FILE *started = open_answer(name, ".started", "wb");
    if (started != NULL) {
        fclose(started);
    }
    for (int waited = 0; waited < LONGEST_STAY_SECONDS * 100 && !was_open(open_answer(name, ".go", "rb")); waited++) {
        wait_a_little();
    }
}

static int exit_code_of(const char *name) {
    int code = 0;
    FILE *file = open_part(name, ".code");
    if (file != NULL) {
        code = fscanf(file, "%d", &code) == 1 ? code : 0;
        fclose(file);
    }
    return code;
}

/** Puts line behind what is there in one step, so that calls at the same time keep each a line of their own. */
static void append_line(const char *path, const char *line) {
#if defined(_WIN32)
    HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD written = 0;
    if (file != INVALID_HANDLE_VALUE) {
        WriteFile(file, line, (DWORD)strlen(line), &written, NULL);
        CloseHandle(file);
    }
#else
    int file = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (file >= 0) {
        ssize_t written = write(file, line, strlen(line));
        (void)written;
        close(file);
    }
#endif
}

static void record_call(int count, char **arguments) {
    static char line[LONGEST_CALL];
    char path[LONGEST_PATH];
    size_t length = 0;
    for (int index = 1; index < count && length < sizeof line - 1; index++) {
        length += (size_t)snprintf(line + length, sizeof line - length, "%s%s", index == 1 ? "" : " ", arguments[index]);
    }
    length = length < sizeof line - 1 ? length : sizeof line - 2;
    line[length] = '\n';
    line[length + 1] = '\0';
    path_of(path, "calls", "");
    append_line(path, line);
}

/** The words before the first option, or the first option alone without its dashes. */
static void name_call(char *name, size_t size, int count, char **arguments) {
    size_t length = 0;
    name[0] = '\0';
    for (int index = 1; index < count && length < size; index++) {
        if (arguments[index][0] == '-' && index > 1) {
            return;
        }
        const char *word = arguments[index] + strspn(arguments[index], "-");
        length += (size_t)snprintf(name + length, size - length, "%s%s", length == 0 ? "" : "-", word);
        if (word != arguments[index]) {
            return;
        }
    }
}

int main(int count, char **arguments) {
    char name[256];
#if defined(_WIN32)
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif
    name_call(name, sizeof name, count, arguments);
    record_call(count, arguments);
    stay_when_told(name);
    copy_to(name, ".out", stdout);
    copy_to(name, ".err", stderr);
    return exit_code_of(name);
}
