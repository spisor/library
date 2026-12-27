#ifndef RUNTIME_TEST_PSEUDO_TERMINAL_H
#define RUNTIME_TEST_PSEUDO_TERMINAL_H

#include "check.h"
#include "pause.h"
#include "spisor/allocation.h"
#include "terminal_screen.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#endif

/** @file A program in a terminal of its own, which a test reads and types into. Including it takes _XOPEN_SOURCE 700. */

#define TERMINAL_PATIENCE_MILLISECONDS 30000.0
/** Longer than the terminal waits before it takes the next key for part of a paste. */
#define TERMINAL_KEY_MILLISECONDS 150
#define TERMINAL_WRITTEN_SIZE 1000000

typedef struct pseudo_terminal {
    terminal_screen screen;
    /** Everything the program wrote. */
    char *written;
    size_t written_length;
#if defined(_WIN32)
    HPCON console;
    HANDLE reads;
    HANDLE writes;
    PROCESS_INFORMATION program;
#else
    int controller;
    pid_t program;
#endif
} pseudo_terminal;

#if defined(_WIN32)
static inline void open_console(pseudo_terminal *terminal) {
    HANDLE program_reads = NULL;
    HANDLE program_writes = NULL;
    COORD size = {(SHORT)terminal->screen.columns, SCREEN_LINES};
    CHECK(CreatePipe(&program_reads, &terminal->writes, NULL, 0) && CreatePipe(&terminal->reads, &program_writes, NULL, 0));
    CHECK(SUCCEEDED(CreatePseudoConsole(size, program_reads, program_writes, 0, &terminal->console)));
    CloseHandle(program_reads);
    CloseHandle(program_writes);
}

static inline void start_in_console(pseudo_terminal *terminal, const char *command) {
    STARTUPINFOEXA startup;
    SIZE_T size = 0;
    char line[4096];
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    startup.lpAttributeList = spisor_memory_allocate(size);
    CHECK((size_t)snprintf(line, sizeof line, "%s", command) < sizeof line);
    CHECK(InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size) &&
          UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, terminal->console,
                                    sizeof terminal->console, NULL, NULL));
    CHECK(CreateProcessA(NULL, line, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &startup.StartupInfo,
                         &terminal->program));
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    spisor_memory_release(startup.lpAttributeList);
}

static inline void terminal_type_bytes(pseudo_terminal *terminal, const char *bytes) {
    DWORD written = 0;
    CHECK(WriteFile(terminal->writes, bytes, (DWORD)strlen(bytes), &written, NULL));
}

/** Reads what there is to read without waiting for more; how much that was. */
static inline size_t terminal_read(pseudo_terminal *terminal, char *bytes, size_t size) {
    DWORD ready = 0;
    DWORD length = 0;
    if (!PeekNamedPipe(terminal->reads, NULL, 0, NULL, &ready, NULL) || ready == 0 ||
        !ReadFile(terminal->reads, bytes, (DWORD)size, &length, NULL)) {
        return 0;
    }
    return length;
}

static inline void terminal_start_program(pseudo_terminal *terminal, const char *program, const char *mode, const char *page) {
    char command[4096];
    CHECK((size_t)snprintf(command, sizeof command, "\"%s\" %s %s", program, mode, page) < sizeof command);
    open_console(terminal);
    start_in_console(terminal, command);
}

/** What the program exited with, -1 while it runs. */
static inline long terminal_exit_code(pseudo_terminal *terminal) {
    DWORD code = 0;
    if (WaitForSingleObject(terminal->program.hProcess, 0) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(terminal->program.hProcess, &code)) {
        return -1;
    }
    return (long)code;
}

static inline void terminal_kill(pseudo_terminal *terminal) {
    TerminateProcess(terminal->program.hProcess, 1);
    WaitForSingleObject(terminal->program.hProcess, INFINITE);
}

/** @implNote What is not read yet has to be given up first: older consoles wait for it to be read while they close. */
static inline void terminal_release(pseudo_terminal *terminal) {
    CloseHandle(terminal->reads);
    ClosePseudoConsole(terminal->console);
    CloseHandle(terminal->writes);
    CloseHandle(terminal->program.hThread);
    CloseHandle(terminal->program.hProcess);
}
#else
static inline void become_program(const char *name, const char *program, const char *mode, const char *page) {
    setsid();
    int side = open(name, O_RDWR);
    dup2(side, 0);
    dup2(side, 1);
    dup2(side, 2);
    if (side > 2) {
        close(side);
    }
    execl(program, program, mode, page, (char *)NULL);
    _exit(127);
}

static inline void terminal_start_program(pseudo_terminal *terminal, const char *program, const char *mode, const char *page) {
    struct winsize size = {SCREEN_LINES, (unsigned short)terminal->screen.columns, 0, 0};
    terminal->controller = posix_openpt(O_RDWR | O_NOCTTY);
    const char *name = terminal->controller >= 0 && grantpt(terminal->controller) == 0 && unlockpt(terminal->controller) == 0
                           ? ptsname(terminal->controller)
                           : NULL;
    CHECK(name != NULL && ioctl(terminal->controller, TIOCSWINSZ, &size) == 0);
    fcntl(terminal->controller, F_SETFD, FD_CLOEXEC);
    terminal->program = fork();
    if (terminal->program == 0) {
        become_program(name, program, mode, page);
    }
    CHECK(terminal->program > 0);
}

static inline void terminal_type_bytes(pseudo_terminal *terminal, const char *bytes) {
    CHECK(write(terminal->controller, bytes, strlen(bytes)) == (ssize_t)strlen(bytes));
}

/** Reads what there is to read without waiting for more; how much that was. */
static inline size_t terminal_read(pseudo_terminal *terminal, char *bytes, size_t size) {
    struct pollfd waiting = {terminal->controller, POLLIN, 0};
    ssize_t length = poll(&waiting, 1, 0) > 0 ? read(terminal->controller, bytes, size) : 0;
    return length < 0 ? 0 : (size_t)length;
}

/** What the program exited with, -1 while it runs. */
static inline long terminal_exit_code(pseudo_terminal *terminal) {
    int status = 0;
    if (waitpid(terminal->program, &status, WNOHANG) != terminal->program) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static inline void terminal_kill(pseudo_terminal *terminal) {
    kill(terminal->program, SIGKILL);
    waitpid(terminal->program, NULL, 0);
}

static inline void terminal_release(pseudo_terminal *terminal) {
    close(terminal->controller);
}
#endif

/** Starts program with the words mode and page in a terminal so many columns wide. */
static inline void terminal_start(pseudo_terminal *terminal, int columns, const char *program, const char *mode,
                                  const char *page) {
    memset(terminal, 0, sizeof *terminal);
    screen_start(&terminal->screen, columns);
    terminal->written = spisor_memory_allocate_zeroed(TERMINAL_WRITTEN_SIZE, 1);
    CHECK(terminal->written != NULL);
    terminal_start_program(terminal, program, mode, page);
}

/** Takes in what the program wrote so far. */
static inline void terminal_look(pseudo_terminal *terminal) {
    char bytes[4096];
    size_t length;
    while ((length = terminal_read(terminal, bytes, sizeof bytes)) > 0) {
        CHECK(terminal->written_length + length < TERMINAL_WRITTEN_SIZE);
        memcpy(terminal->written + terminal->written_length, bytes, length);
        terminal->written_length += length;
        for (size_t index = 0; index < length; index++) {
            screen_take(&terminal->screen, (unsigned char)bytes[index]);
        }
    }
}

static inline int terminal_shows(pseudo_terminal *terminal, const char *text) {
    terminal_look(terminal);
    return strstr(screen_text(&terminal->screen), text) != NULL;
}

/** Waits until text stands in one line of the screen. */
static inline void terminal_wait_for(pseudo_terminal *terminal, const char *text) {
    double started = runtime_now_milliseconds();
    while (!terminal_shows(terminal, text)) {
        if (runtime_now_milliseconds() - started > TERMINAL_PATIENCE_MILLISECONDS) {
            fprintf(stderr, "`%s` never came; the terminal shows:\n%s", text, screen_text(&terminal->screen));
            check_failures++;
            return;
        }
        runtime_pause_milliseconds(20);
    }
}

/** Presses one key, by the bytes a terminal sends for it. */
static inline void terminal_press(pseudo_terminal *terminal, const char *key) {
    terminal_type_bytes(terminal, key);
    runtime_pause_milliseconds(TERMINAL_KEY_MILLISECONDS);
    terminal_look(terminal);
}

static inline void terminal_type(pseudo_terminal *terminal, const char *text) {
    for (; *text != '\0'; text++) {
        const char key[] = {*text, '\0'};
        terminal_press(terminal, key);
    }
}

/** Waits for the program's end and releases the terminal, all it wrote left in `written`; what it exited with. */
static inline long terminal_finish(pseudo_terminal *terminal) {
    double started = runtime_now_milliseconds();
    long code = terminal_exit_code(terminal);
    while (code == -1 && runtime_now_milliseconds() - started < TERMINAL_PATIENCE_MILLISECONDS) {
        terminal_look(terminal);
        runtime_pause_milliseconds(20);
        code = terminal_exit_code(terminal);
    }
    if (code == -1) {
        fprintf(stderr, "the program never ended; the terminal shows:\n%s", screen_text(&terminal->screen));
        check_failures++;
        terminal_kill(terminal);
    }
    terminal_look(terminal);
    terminal_release(terminal);
    return code;
}

#endif
