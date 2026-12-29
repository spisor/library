#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "process_alive.h"

#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#include <windows.h>
#include <aclapi.h>
#include <debugapi.h>
#define make_folder(path) _mkdir(path)
#define process_id() ((long)GetCurrentProcessId())
#else
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#include <sys/ptrace.h>
#endif
#define make_folder(path) mkdir(path, 0700)
#define process_id() ((long)getpid())
#endif

/**
 * @file
 * A native language host's entry as child_start_test needs one, run as `<runtime binary> <language> <loader> action
 * <plugin> <action> <input> <result>`, making the result's folder as runtime's run does. It writes {consoleWindow,
 * mark, arguments} to the file SPISOR_FIXTURE_REPORT names, `mark` the value of SPISOR_FIXTURE_MARK, then runs the
 * action: `greet` writes "hello" to the result path and exits 0, as plugin-stub's greet answers; `fail` writes a line
 * to standard error and exits 3; `fail-silently` exits 4; `garbage` writes a result that is no JSON; `noisy` writes
 * NOISY_LENGTH bytes of standard error, a warning first, then a euro sign whose last two bytes start the final
 * RUNTIME_RUN_OUTPUT_LIMIT, then filler, an invalid byte, a NUL and its error last, and exits 5; `take-secret` adds
 * what its standard input holds to the report as `handed` and writes "taken" to the result path; `tell-secret` writes
 * what its standard input holds to standard error and exits 3; `tell-secret-early` does too, then writes so much filler
 * that the output kept begins inside the secret; `ask-place` asks for `tags` when its input holds none; `crash` exits as an
 * access violation does on Windows, 0xC0000005; `hang` starts this program again as `<program> grandchild`, writes its
 * own pid and start to `child` in the folder SPISOR_FIXTURE_PIDS names, and never exits, the grandchild writing its own
 * to `grandchild` there and never exiting either; `hang-large` does as `hang` with a grandchild that holds
 * LARGE_BYTES of memory and no stream, so the system takes a while to end it and no pipe tells of it;
 * `hang-threads` does as `hang-large` with a grandchild of several threads whose first one has ended; `hang-held` has a
 * process outside its group hold it as a debugger, so the system keeps it from ending until that one ends, whose pid stands
 * in `grandchild`; `hang-closed`, on Windows, does as `hang` with a grandchild nobody may open; `late-garbage-place` writes `child` there too and does as `garbage` once a file `go` stands beside it; `spoil-place`
 * leaves no list in the setting `asked` of its plugin and then ends as its input's `name` says; any other writes nothing
 * and exits 0.
 */

#define ACTION_ARGUMENTS 9
#define LARGE_BYTES ((size_t)256 * 1024 * 1024)
#define THREADS 12
#define SECONDS_A_DAY 86400
#define HELD_VARIABLE "SPISOR_FIXTURE_HELD"
#define OUTPUT_LIMIT 4096
#define WARNING_LENGTH 1000
/** How much of what `tell-secret-early` tells stands in the output kept, its beginning cut off. */
#define SECRET_END_KEPT 20
#define NOISY_ERROR "invalid \xFF here, nul \0 here, the action's own error"

/** The standard error `noisy` writes, through one fwrite so a NUL in it reaches the pipe. */
static void write_noise(void) {
    static char noise[WARNING_LENGTH + 1 + OUTPUT_LIMIT];
    size_t error_length = sizeof NOISY_ERROR - 1;
    memset(noise, 'w', WARNING_LENGTH);
    memcpy(noise + WARNING_LENGTH, "\xE2\x82\xAC", 3);
    memset(noise + WARNING_LENGTH + 3, 'y', OUTPUT_LIMIT - 2 - error_length);
    memcpy(noise + sizeof noise - error_length, NOISY_ERROR, error_length);
    fwrite(noise, 1, sizeof noise, stderr);
    fflush(stderr);
}

static int has_console_window(void) {
#if defined(_WIN32)
    return GetConsoleWindow() != NULL;
#else
    return 0;
#endif
}

static void write_escaped(FILE *file, const char *text) {
    fputc('"', file);
    for (; text != NULL && *text != '\0'; text++) {
        if (*text == '"' || *text == '\\') {
            fputc('\\', file);
        }
        fputc(*text, file);
    }
    fputc('"', file);
}

/** What standard input holds up to its end, in fixed storage. */
static const char *handed(void) {
    static char text[4096];
    size_t length = fread(text, 1, sizeof text - 1, stdin);
    text[length] = 0;
    return text;
}

static int takes_secret(int count, char **arguments) {
    return count == ACTION_ARGUMENTS && (strcmp(arguments[6], "take-secret") == 0 || strcmp(arguments[6], "add-place") == 0);
}

static void report(int count, char **arguments) {
    const char *path = getenv("SPISOR_FIXTURE_REPORT");
    FILE *file = path == NULL ? NULL : fopen(path, "wb");
    if (file == NULL) {
        return;
    }
    fprintf(file, "{\"consoleWindow\": %s, \"mark\": ", has_console_window() ? "true" : "false");
    write_escaped(file, getenv("SPISOR_FIXTURE_MARK"));
    fputs(", \"arguments\": [", file);
    for (int index = 1; index < count; index++) {
        fputs(index == 1 ? "" : ", ", file);
        write_escaped(file, arguments[index]);
    }
    fputs("]", file);
    if (takes_secret(count, arguments)) {
        fputs(", \"handed\": ", file);
        write_escaped(file, handed());
    }
    fputs("}", file);
    fclose(file);
}

/** Makes the folder path ends in, the results folder, as runtime_write_result makes it when missing. */
static void make_parent(const char *path) {
    char parent[4096];
    snprintf(parent, sizeof parent, "%s", path);
    char *last = strrchr(parent, '/');
    char *other = strrchr(parent, '\\');
    last = other != NULL && (last == NULL || other > last) ? other : last;
    if (last != NULL) {
        *last = '\0';
        make_folder(parent);
    }
}

/** Copies the access store of plugin-stub as this run finds it to the report's path with `.store` after it. */
static void keep_access_store(void) {
    const char *portable = getenv("SPISOR_HOME");
    const char *report_file = getenv("SPISOR_FIXTURE_REPORT");
    char from[4096];
    char to[4096];
    char text[4096];
    snprintf(from, sizeof from, "%s/access/plugin-stub.json", portable == NULL ? "" : portable);
    FILE *read = fopen(from, "rb");
    size_t length = read == NULL ? 0 : fread(text, 1, sizeof text, read);
    snprintf(to, sizeof to, "%s.store", report_file == NULL ? "" : report_file);
    FILE *file = report_file == NULL ? NULL : fopen(to, "wb");
    if (file != NULL) {
        fwrite(text, 1, length, file);
        fclose(file);
    }
    if (read != NULL) {
        fclose(read);
    }
}

static void spoil_access_store(void) {
    const char *portable = getenv("SPISOR_HOME");
    char path[4096];
    snprintf(path, sizeof path, "%s/access/plugin-stub.json", portable == NULL ? "" : portable);
    FILE *file = fopen(path, "wb");
    if (file != NULL) {
        fputs("{\"asked\":\"no list\"}", file);
        fclose(file);
    }
}

static int write_result(const char *path, const char *text) {
    make_parent(path);
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return 2;
    }
    fputs(text, file);
    return fclose(file) == 0 ? 0 : 2;
}

/** Writes this process's id and when it started to `name` in the folder SPISOR_FIXTURE_PIDS names. */
static void write_pid(const char *name) {
    char path[4096];
    const char *folder = getenv("SPISOR_FIXTURE_PIDS");
    snprintf(path, sizeof path, "%s/%s", folder == NULL ? "." : folder, name);
    FILE *file = fopen(path, "wb");
    if (file != NULL) {
        fprintf(file, "%ld %.17g", process_id(), runtime_process_start((double)process_id()));
        fclose(file);
    }
}

static void rest_a_second(void) {
#if defined(_WIN32)
    Sleep(1000);
#else
    sleep(1);
#endif
}

static void wait_for_ever(void) {
    for (;;) {
        rest_a_second();
    }
}

/** Waits until a file `go` stands in the folder SPISOR_FIXTURE_PIDS names. */
static void wait_to_go(void) {
    char path[4096];
    const char *folder = getenv("SPISOR_FIXTURE_PIDS");
    FILE *file = NULL;
    if ((size_t)snprintf(path, sizeof path, "%s/go", folder == NULL ? "." : folder) >= sizeof path) {
        exit(1);
    }
    while ((file = fopen(path, "rb")) == NULL) {
        rest_a_second();
    }
    fclose(file);
}

static void start_grandchild(const char *program, const char *kind) {
#if defined(_WIN32)
    _spawnl(_P_NOWAIT, program, "action-fixture", kind, NULL);
#else
    if (fork() == 0) {
        execl(program, program, kind, (char *)NULL);
        _exit(127);
    }
#endif
}

/**
 * Starts this program again as `<program> grandchild` outside the job or process group it runs in: on Windows with
 * CREATE_BREAKAWAY_FROM_JOB, elsewhere after setsid; 0 when the start was refused.
 */
static int start_grandchild_outside(const char *program, const char *kind) {
#if defined(_WIN32)
    char line[4200];
    snprintf(line, sizeof line, "\"%s\" %s", program, kind);
    STARTUPINFOA startup;
    PROCESS_INFORMATION information;
    memset(&startup, 0, sizeof startup);
    startup.cb = sizeof startup;
    if (!CreateProcessA(program, line, NULL, NULL, FALSE, CREATE_BREAKAWAY_FROM_JOB | CREATE_NO_WINDOW, NULL, NULL,
                        &startup, &information)) {
        fprintf(stderr, "breakaway refused: %lu\n", (unsigned long)GetLastError());
        return 0;
    }
    CloseHandle(information.hThread);
    CloseHandle(information.hProcess);
    return 1;
#else
    pid_t forked = fork();
    if (forked == 0) {
        if (setsid() < 0) {
            _exit(126);
        }
        execl(program, program, kind, (char *)NULL);
        _exit(127);
    }
    return forked > 0;
#endif
}

static void hang(const char *program, const char *kind) {
    start_grandchild(program, kind);
    write_pid("child");
    wait_for_ever();
}

static void take_much_memory(void) {
    char *held = malloc(LARGE_BYTES);
    if (held == NULL) {
        exit(2);
    }
    memset(held, 1, LARGE_BYTES);
    fclose(stdout);
    fclose(stderr);
}

static void hold_much_memory(void) {
    take_much_memory();
    write_pid("grandchild");
    wait_for_ever();
}

/** @implNote It returns, unlike wait_for_ever, behind which a thread's own return counts as code never reached. */
static void rest_a_day(void) {
    for (int second = 0; second < SECONDS_A_DAY; second++) {
        rest_a_second();
    }
}

#if defined(_WIN32)
static DWORD WINAPI wait_beside(LPVOID tells) {
#else
static void *wait_beside(void *tells) {
#endif
    if (tells != NULL) {
        rest_a_second();
        write_pid("grandchild");
    }
    rest_a_day();
    return 0;
}

/** Leaves the memory to threads, of which the last tells once the first of the process has ended. */
static void hold_much_memory_in_threads(void) {
    static int tells;
    take_much_memory();
    for (int index = 1; index <= THREADS; index++) {
        void *given = index == THREADS ? &tells : NULL;
#if defined(_WIN32)
        CreateThread(NULL, 0, wait_beside, given, 0, NULL);
#else
        pthread_t thread;
        pthread_create(&thread, NULL, wait_beside, given);
#endif
    }
#if defined(_WIN32)
    ExitThread(0);
#else
    pthread_exit(NULL);
#endif
}

/** Has the system keep the process HELD_VARIABLE names from ending while this one runs. */
static void hold_as_debugger(void) {
    const char *named = getenv(HELD_VARIABLE);
    long pid = named == NULL ? 0 : strtol(named, NULL, 10);
#if defined(_WIN32)
    int holds = DebugActiveProcess((DWORD)pid) != 0;
#elif defined(__linux__)
    int holds = ptrace(PTRACE_SEIZE, (pid_t)pid, NULL, NULL) == 0;
#else
    int holds = 0;
    (void)pid;
#endif
    if (!holds) {
        exit(2);
    }
    write_pid("grandchild");
    wait_for_ever();
}

#if defined(_WIN32)
/** Lets nobody open this process, by an access list that names no one. */
static void hang_closed(void) {
    ACL nobody;
    InitializeAcl(&nobody, sizeof nobody, ACL_REVISION);
    if (SetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &nobody, NULL) !=
        ERROR_SUCCESS) {
        exit(2);
    }
    write_pid("grandchild");
    wait_for_ever();
}
#endif

static void hang_held(const char *program) {
    char own[32];
    snprintf(own, sizeof own, "%ld", process_id());
#if defined(_WIN32)
    _putenv_s(HELD_VARIABLE, own);
#else
    setenv(HELD_VARIABLE, own, 1);
#endif
#if defined(__linux__)
    prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
#endif
    write_pid("child");
    start_grandchild_outside(program, "holder");
    wait_for_ever();
}

/** Ends as the `name` of input says, writing nothing for one it does not know. */
static int end_as_named(const char *input, const char *result) {
    static const char *const RESULTS[][2] = {
        {"\"question\"", "{\"ask\":{\"input\":\"tags\",\"say\":\"Which tags?\"}}"},
        {"\"told\"", "{\"said\":\"It answers.\",\"count\":2}"},
        {"\"untold\"", "{\"count\":2}"},
        {"\"line\"", "{\"said\":\"Saved.\\r\\n\"}"},
        {"\"loose-line\"", "{\"said\":\"saved \\n\\n\"}"},
        {"\"blank\"", "{\"said\":\" \\n\"}"},
        {"\"text\"", "\"taken\""},
        {"\"list\"", "[1,2]"},
        {"\"garbage\"", "not json"},
    };
    if (strstr(input, "\"fail\"") != NULL) {
        fputs("the place could not be reached", stderr);
        return 3;
    }
    for (size_t index = 0; index < sizeof RESULTS / sizeof *RESULTS; index++) {
        if (strstr(input, RESULTS[index][0]) != NULL) {
            return write_result(result, RESULTS[index][1]);
        }
    }
    return 0;
}

int main(int count, char **arguments) {
    if (count == 2 && strcmp(arguments[1], "grandchild") == 0) {
        write_pid("grandchild");
        wait_for_ever();
    }
    if (count == 2 && strcmp(arguments[1], "large-grandchild") == 0) {
        hold_much_memory();
    }
    if (count == 2 && strcmp(arguments[1], "threaded-grandchild") == 0) {
        hold_much_memory_in_threads();
    }
#if defined(_WIN32)
    if (count == 2 && strcmp(arguments[1], "closed-grandchild") == 0) {
        hang_closed();
    }
#endif
    if (count == 2 && strcmp(arguments[1], "holder") == 0) {
        hold_as_debugger();
    }
    report(count, arguments);
    if (count != ACTION_ARGUMENTS || strcmp(arguments[4], "action") != 0) {
        fputs("action-fixture: expected <runtime binary> <language> <loader> action <plugin> <action> <input> <result>\n",
              stderr);
        return 2;
    }
    const char *action = arguments[6];
    const char *result = arguments[8];
    fputs("written to standard output, which no caller reads\n", stdout);
    if (strcmp(action, "greet") == 0) {
        return write_result(result, "\"hello\"");
    }
    if (strcmp(action, "take-secret") == 0 || strcmp(action, "add-place") == 0 ||
        strcmp(action, "remove-place") == 0) {
        return write_result(result, "\"taken\"");
    }
    if (strcmp(action, "look-place") == 0) {
        keep_access_store();
    }
    if (strcmp(action, "spoil-place") == 0) {
        spoil_access_store();
        return end_as_named(arguments[7], result);
    }
    if (strcmp(action, "ask-twice") == 0 && strstr(arguments[7], "\"fail\"") != NULL) {
        fputs("asked and failed", stderr);
        return 3;
    }
    if (strcmp(action, "ask-twice") == 0 || strcmp(action, "ask-place") == 0 || strcmp(action, "look-place") == 0) {
        const char *asks = strstr(arguments[7], "\"tags\"") == NULL ? "{\"ask\":{\"input\":\"tags\",\"say\":\"which?\"}}" : "{}";
        return write_result(result, asks);
    }
    if (strcmp(action, "tell-secret") == 0 || strcmp(action, "tell-secret-place") == 0) {
        fprintf(stderr, "refused %s\n", handed());
        return 3;
    }
    if (strcmp(action, "tell-secret-early") == 0) {
        fprintf(stderr, "%s", handed());
        for (int written = 0; written < OUTPUT_LIMIT - SECRET_END_KEPT; written++) {
            fputc('y', stderr);
        }
        return 3;
    }
    if (strcmp(action, "late-garbage-place") == 0) {
        write_pid("child");
        wait_to_go();
        return write_result(result, "not json");
    }
    if (strcmp(action, "garbage") == 0) {
        return write_result(result, "not json");
    }
    if (strcmp(action, "fail-with-reason") == 0) {
        fputs("a line of the log\n", stderr);
        return write_result(result, "\"the plugin said why\"") == 0 ? 1 : 2;
    }
    if (strcmp(action, "fail") == 0) {
        fputs("  the fixture's action failed\n", stderr);
        return 3;
    }
    if (strcmp(action, "noisy") == 0) {
        write_noise();
        return 5;
    }
    if (strcmp(action, "hang") == 0 || strcmp(action, "hang-place") == 0) {
        hang(arguments[0], "grandchild");
    }
    if (strcmp(action, "hang-large") == 0) {
        hang(arguments[0], "large-grandchild");
    }
    if (strcmp(action, "hang-threads") == 0) {
        hang(arguments[0], "threaded-grandchild");
    }
    if (strcmp(action, "hang-closed") == 0) {
        hang(arguments[0], "closed-grandchild");
    }
    if (strcmp(action, "hang-held") == 0) {
        hang_held(arguments[0]);
    }
    if (strcmp(action, "linger") == 0) {
        start_grandchild(arguments[0], "grandchild");
        write_pid("child");
        return write_result(result, "\"done\"");
    }
    if (strcmp(action, "breakaway") == 0) {
        if (!start_grandchild_outside(arguments[0], "grandchild")) {
            return 6;
        }
        write_pid("child");
        return write_result(result, "\"outside\"");
    }
#if defined(_WIN32)
    if (strcmp(action, "crash") == 0) {
        ExitProcess(0xC0000005u);
    }
#endif
    return strcmp(action, "fail-silently") == 0 ? 4 : 0;
}
