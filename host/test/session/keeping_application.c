/**
 * @file
 * An application whose front door runs inside it, as OpenCode's server is: its entry has spisor-host keep the session
 * for this process, then runs the host program of the loader's front door on threads of its own, and starts it again
 * each time it ends, and once no answer runs after the keeper said that the session changed. `<control>.end` ends the
 * application, and `<control>.stop` the host once more, removed as it is read. With `<control>.unread` it stops reading
 * its keeper once that is ready, and `<control>.second`, removed too, has it start a second one and close that again.
 * Each start adds a line to `<control>.starts`: the host's number, and once it ended its exit code.
 *
 * keeping-application <spisor-host> <runtime> <core> <language> <loader id> <control>
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#include <process.h>
#define process_id() _getpid()
#else
#include <fcntl.h>
#include <unistd.h>
#define process_id() getpid()
#endif

#include <weivel/c/program.h>

#include "pause.h"
#include "thread.h"

#if defined(__APPLE__)
#include <dlfcn.h>
#include <mach-o/dyld.h>

const char *__asan_default_options(void);
const char *__asan_default_options(void) {
    return "handle_segv=0:handle_sigbus=0:handle_abort=0:handle_sigill=0:handle_sigfpe=0:abort_on_error=1";
}

static void say_line(const char *what, const void *header) {
    Dl_info info;
    FILE *file = fopen("/tmp/images.log", "ab");
    memset(&info, 0, sizeof info);
    if (header != NULL) {
        dladdr(header, &info);
    }
    fprintf(file, "%d %s %p %s\n", (int)getpid(), what, header, info.dli_fname == NULL ? "" : info.dli_fname);
    fclose(file);
}

static void say_added(const struct mach_header *header, intptr_t slide) {
    (void)slide;
    say_line("added", header);
}

static void say_removed(const struct mach_header *header, intptr_t slide) {
    (void)slide;
    say_line("removed", header);
}

static void watch_images(void) {
    _dyld_register_func_for_add_image(say_added);
    _dyld_register_func_for_remove_image(say_removed);
}
#else
#define say_line(what, header) ((void)0)
#define watch_images() ((void)0)
#endif

#define LOOK_MILLISECONDS 20
/** How long the entry waits after a host that ended at once, so one that cannot start is not started without pause. */
#define AGAIN_MILLISECONDS 200

#if defined(_WIN32)
typedef HANDLE pipe_end;
#define close_end CloseHandle
#else
typedef int pipe_end;
#define close_end close
#endif

/** One keeper of the session: where its input is held open, and where what it says is read. */
typedef struct keeper {
    pipe_end held;
    pipe_end said;
} keeper;

typedef struct application {
    const char *runtime;
    const char *core;
    const char *language;
    const char *loader_id;
    const char *control;
    const char *spisor_host;
    unsigned starts;
    keeper first;
    /** How often the first keeper said that the session changed. */
    volatile unsigned changes;
} application;

static FILE *control_file(const application *self, const char *name, const char *mode) {
    char path[2048];
    snprintf(path, sizeof path, "%s.%s", self->control, name);
    return fopen(path, mode);
}

static int is_told(const application *self, const char *name, int takes) {
    char path[2048];
    FILE *file = control_file(self, name, "rb");
    if (file == NULL) {
        return 0;
    }
    fclose(file);
    snprintf(path, sizeof path, "%s.%s", self->control, name);
    if (takes) {
        remove(path);
    }
    return 1;
}

static void note(const application *self, const char *text) {
    FILE *file = control_file(self, "starts", "ab");
    if (file != NULL) {
        fprintf(file, "%u %s\n", self->starts, text);
        fclose(file);
    }
}

static weivel_c_status log_line(void *data, const weivel_c_log_record *record) {
    (void)data;
    fprintf(stderr, "%s\n", record->text);
    fflush(stderr);
    return WEIVEL_C_STATUS_OK;
}

/** Starts spisor-host to keep the session for this process, whose end it hears by its input; 1 once it said ready. */
#if defined(_WIN32)
static int is_session_kept(const application *self, keeper *started_keeper) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    HANDLE input = NULL;
    HANDLE held = NULL;
    HANDLE said = NULL;
    HANDLE output = NULL;
    char line[4096];
    char word[16];
    DWORD count = 0;
    STARTUPINFOA startup;
    PROCESS_INFORMATION started;
    memset(&startup, 0, sizeof startup);
    CreatePipe(&input, &held, &inherited, 0);
    CreatePipe(&said, &output, &inherited, 0);
    SetHandleInformation(held, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(said, HANDLE_FLAG_INHERIT, 0);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = output;
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    snprintf(line, sizeof line, "\"%s\" session %s --for %d", self->spisor_host, self->loader_id, (int)process_id());
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, DETACHED_PROCESS, NULL, NULL, &startup, &started)) {
        return 0;
    }
    CloseHandle(started.hThread);
    CloseHandle(started.hProcess);
    CloseHandle(input);
    CloseHandle(output);
    started_keeper->held = held;
    started_keeper->said = said;
    return ReadFile(said, word, sizeof word, &count, NULL) && count > 0;
}

static int read_said(const application *self, char *byte) {
    DWORD count = 0;
    return ReadFile(self->first.said, byte, 1, &count, NULL) && count == 1;
}
#else
static int is_session_kept(const application *self, keeper *started_keeper) {
    int input[2];
    int output[2];
    char holder[32];
    char word[16];
    snprintf(holder, sizeof holder, "%d", (int)process_id());
    if (pipe(input) != 0 || pipe(output) != 0) {
        return 0;
    }
    fcntl(input[1], F_SETFD, FD_CLOEXEC);
    fcntl(output[0], F_SETFD, FD_CLOEXEC);
    if (fork() == 0) {
        setsid();
        dup2(input[0], 0);
        dup2(output[1], 1);
        execl(self->spisor_host, self->spisor_host, "session", self->loader_id, "--for", holder, (char *)NULL);
        _exit(127);
    }
    close(input[0]);
    close(output[1]);
    started_keeper->held = input[1];
    started_keeper->said = output[0];
    return read(output[0], word, sizeof word) > 0;
}

static int read_said(const application *self, char *byte) {
    return read(self->first.said, byte, 1) == 1;
}
#endif

/** Counts the lines the keeper writes, each saying that the session changed, until it ends. */
static void count_changes(void *argument) {
    application *self = argument;
    char byte = 0;
    while (read_said(self, &byte)) {
        self->changes += byte == '\n';
    }
}

/** Has a second keeper hold the session for this process and closes it again, as an entry that opens anew may. */
static void keep_twice(application *self) {
    keeper second;
    int kept = is_session_kept(self, &second);
    close_end(second.held);
    note(self, kept ? "was kept twice" : "has no second keeper");
}

/** One run of the host program, awaited beside the control files. */
typedef struct host_run {
    weivel_c_running_program *program;
    uint32_t exit_code;
    volatile int ended;
} host_run;

static void await_end(void *argument) {
    host_run *run = argument;
    weivel_c_running_program_wait(run->program, &run->exit_code);
    run->ended = 1;
}

/** Runs the host until it ends by itself or is told to stop, its number and exit code noted; 1 to start it again. */
static int serve_once(application *self) {
    const char *arguments[] = {self->language, self->loader_id, "in-process"};
    weivel_c_program_options options;
    host_run run = {NULL, WEIVEL_C_PROGRAM_FAILED_RUN_EXIT, 0};
    runtime_thread waiter;
    char text[32];
    int goes_on = 1;
    unsigned changes = self->changes;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    options.host_library = self->runtime;
    options.arguments = arguments;
    options.argument_count = 3;
    options.core_library = self->core;
    options.log.write = log_line;
    self->starts++;
    if (weivel_c_program_start(&options, &run.program) != WEIVEL_C_STATUS_OK ||
        !runtime_thread_start(&waiter, await_end, &run)) {
        note(self, "never ran");
        return 0;
    }
    note(self, run.ended ? "ended at once" : "runs");
    while (!run.ended) {
        goes_on = !is_told(self, "end", 0);
        if (is_told(self, "second", 1)) {
            keep_twice(self);
        }
        int is_outdated = self->changes != changes && !is_told(self, "answering", 0);
        if (!goes_on || is_outdated || is_told(self, "stop", 1)) {
            weivel_c_running_program_stop(run.program);
            break;
        }
        runtime_pause_milliseconds(LOOK_MILLISECONDS);
    }
    runtime_thread_join(&waiter);
    weivel_c_running_program_free(run.program);
    snprintf(text, sizeof text, "ended %u", (unsigned)run.exit_code);
    note(self, text);
    say_line("run ends", NULL);
    return goes_on;
}

int main(int count, char **arguments) {
    application self;
    runtime_thread reader;
    if (count != 7) {
        return 2;
    }
    watch_images();
    memset(&self, 0, sizeof self);
    self.spisor_host = arguments[1];
    self.runtime = arguments[2];
    self.core = arguments[3];
    self.language = arguments[4];
    self.loader_id = arguments[5];
    self.control = arguments[6];
    if (!is_session_kept(&self, &self.first)) {
        note(&self, "has no session");
        return 1;
    }
    if (is_told(&self, "unread", 0)) {
        close_end(self.first.said);
    } else if (!runtime_thread_start(&reader, count_changes, &self)) {
        return 1;
    }
    while (serve_once(&self)) {
        runtime_pause_milliseconds(AGAIN_MILLISECONDS);
    }
    return 0;
}
