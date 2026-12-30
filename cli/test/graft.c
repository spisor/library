#if !defined(_WIN32)
#define _XOPEN_SOURCE 700
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#define current_folder _getcwd
#else
#include <signal.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#define current_folder getcwd
#endif

/** @file The invented program the command line library's tests start: its first argument says what it does. */

#define OUTLIVES_AFTER_SECONDS 6
#define SAYS_MORE_AFTER_SECONDS 2
#define WAITS_FOR_GO_AT_MOST_MILLISECONDS 90000
#define LOOKS_FOR_GO_EVERY_MILLISECONDS 10

static void sleep_milliseconds(int milliseconds) {
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec left = {milliseconds / 1000, (long)(milliseconds % 1000) * 1000000};
    while (nanosleep(&left, &left) != 0) {
    }
#endif
}

static void sleep_seconds(int seconds) {
    sleep_milliseconds(seconds * 1000);
}

static int write_mark(const char *folder, const char *name) {
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *mark = fopen(path, "wb");
    return mark == NULL || fclose(mark) != 0;
}

static int has_mark(const char *folder, const char *name) {
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    FILE *mark = fopen(path, "rb");
    return mark != NULL && fclose(mark) == 0;
}

/** Starts this program again with word and folder, and goes on. */
static int start_beside(const char *program, const char *word, char *folder) {
#if defined(_WIN32)
    char quoted[4096];
    snprintf(quoted, sizeof quoted, "\"%s\"", folder);
    return _spawnl(_P_NOWAIT, program, program, word, quoted, (char *)NULL) == -1;
#else
    pid_t child = fork();
    if (child == 0) {
        execl(program, program, word, folder, (char *)NULL);
        _exit(127);
    }
    return child < 0;
#endif
}

static int outlive(const char *folder) {
    if (write_mark(folder, "started") != 0) {
        return 1;
    }
    sleep_seconds(OUTLIVES_AFTER_SECONDS);
    return write_mark(folder, "outlived");
}

static int outlive_until_go(const char *folder) {
    if (write_mark(folder, "started") != 0) {
        return 1;
    }
    for (int waited = 0; !has_mark(folder, "go"); waited += LOOKS_FOR_GO_EVERY_MILLISECONDS) {
        if (waited >= WAITS_FOR_GO_AT_MOST_MILLISECONDS) {
            return 1;
        }
        sleep_milliseconds(LOOKS_FOR_GO_EVERY_MILLISECONDS);
    }
    return write_mark(folder, "outlived");
}

static int say_line(void) {
    return fputs("a line\n", stdout) == EOF || fputs("a line\n", stderr) == EOF || fflush(stdout) != 0 || fflush(stderr) != 0;
}

/** Says a line on both streams, marks in folder that it runs, says another later, and marks name if each was taken. */
static int say_on(const char *folder, const char *name) {
    if (say_line() != 0 || write_mark(folder, "started") != 0) {
        return 1;
    }
    sleep_seconds(SAYS_MORE_AFTER_SECONDS);
    return say_line() != 0 || write_mark(folder, name) != 0;
}

/** Marks in folder that it runs, and a second later says bytes letters. */
static int say_late(const char *folder, int bytes) {
    if (write_mark(folder, "started") != 0) {
        return 1;
    }
    sleep_seconds(1);
    for (int index = 0; index < bytes; index++) {
        fputc('a', stdout);
    }
    return 0;
}

static int flood(size_t bytes) {
    for (size_t index = 0; index < bytes; index++) {
        fputc('a', stdout);
        fputc('b', stderr);
    }
    return 0;
}

/** Says half of bytes on each stream, more than anybody keeps, and does not end for an hour. */
static int flood_on(size_t bytes) {
    static char block[65536];
    memset(block, 'a', sizeof block);
    for (size_t said = 0; said < bytes; said += 2 * sizeof block) {
        fwrite(block, 1, sizeof block, stdout);
        fwrite(block, 1, sizeof block, stderr);
    }
    fflush(stdout);
    sleep_seconds(60 * 60);
    return 0;
}

static int count_input(void) {
    int count = 0;
    while (fgetc(stdin) != EOF) {
        count++;
    }
    printf("%d", count);
    return 0;
}

static int name_folder(void) {
    char folder[4096];
    fputs(current_folder(folder, sizeof folder) == NULL ? "(none)" : folder, stdout);
    return 0;
}

#if defined(_WIN32)

static int name_window(void) {
    fputs(GetConsoleWindow() == NULL ? "none" : "a window", stdout);
    return 0;
}

static int run_of_the_system(int count, char **arguments) {
    return count == 2 && strcmp(arguments[1], "window") == 0 ? name_window() : 2;
}

#else

static void draw(void) {
    struct termios settings;
    if (tcgetattr(STDIN_FILENO, &settings) == 0) {
        settings.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG | IEXTEN);
        settings.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
        tcsetattr(STDIN_FILENO, TCSANOW, &settings);
    }
    fputs("\033[?1049h\033[?1003h", stdout);
    fflush(stdout);
}

/** Has the terminal for a group of its own, as a shell does. */
static void take_the_terminal(void) {
    signal(SIGTTOU, SIG_IGN);
    setpgid(0, 0);
    tcsetpgrp(STDIN_FILENO, getpgrp());
}

/** Stops process, this one or with 0 its group, and says so once told to go on. */
static int stop_and_go_on(pid_t process) {
    kill(process, SIGTSTP);
    puts("went-on");
    return 7;
}

static int run_of_the_system(int count, char **arguments) {
    const char *word = count == 2 ? arguments[1] : "";
    if (strcmp(word, "stop-alone") == 0) {
        return stop_and_go_on(getpid());
    }
    if (strcmp(word, "stop-all") == 0) {
        return stop_and_go_on(0);
    }
    if (strcmp(word, "take-draw-and-die") == 0) {
        take_the_terminal();
        draw();
        return raise(SIGKILL);
    }
    if (strcmp(word, "draw") == 0 || strcmp(word, "draw-and-die") == 0) {
        draw();
        return strcmp(word, "draw") == 0 ? 0 : raise(SIGKILL);
    }
    return 2;
}

#endif

static int run(int count, char **arguments) {
    const char *word = count > 1 ? arguments[1] : "";
    if (strcmp(word, "say") == 0 && count == 5) {
        fputs(arguments[2], stdout);
        fputs(arguments[3], stderr);
        return atoi(arguments[4]);
    }
    if (strcmp(word, "outlive") == 0 && count == 3) {
        return outlive(arguments[2]);
    }
    if (strcmp(word, "outlive-until-go") == 0 && count == 3) {
        return outlive_until_go(arguments[2]);
    }
    if (strcmp(word, "say-on") == 0 && count == 3) {
        return start_beside(arguments[0], "say-on-beside", arguments[2]) || say_on(arguments[2], "said-on");
    }
    if (strcmp(word, "say-on-beside") == 0 && count == 3) {
        return say_on(arguments[2], "said-on-beside");
    }
    if (strcmp(word, "say-late") == 0 && count == 4) {
        return say_late(arguments[2], atoi(arguments[3]));
    }
    if (strcmp(word, "leave") == 0 && count == 3) {
        return start_beside(arguments[0], "outlive", arguments[2]);
    }
    if (strcmp(word, "stay") == 0 && count == 3) {
        int failed = start_beside(arguments[0], "outlive", arguments[2]);
        sleep_seconds(60);
        return failed;
    }
    if (strcmp(word, "flood") == 0 && count == 3) {
        return flood((size_t)atoi(arguments[2]));
    }
    if (strcmp(word, "flood-on") == 0 && count == 3) {
        return flood_on((size_t)atoi(arguments[2]));
    }
    if (strcmp(word, "count-input") == 0) {
        return count_input();
    }
    return strcmp(word, "name-folder") == 0 ? name_folder() : run_of_the_system(count, arguments);
}

#if defined(_WIN32)

#define MOST_ARGUMENTS 8

int wmain(int count, wchar_t **wide) {
    static char texts[MOST_ARGUMENTS][4096];
    char *arguments[MOST_ARGUMENTS];
    count = count > MOST_ARGUMENTS ? MOST_ARGUMENTS : count;
    for (int index = 0; index < count; index++) {
        arguments[index] = texts[index];
        WideCharToMultiByte(CP_UTF8, 0, wide[index], -1, texts[index], sizeof texts[index], NULL, NULL);
    }
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    return run(count, arguments);
}

#else

int main(int count, char **arguments) {
    return run(count, arguments);
}

#endif
