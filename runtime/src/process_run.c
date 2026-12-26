#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#elif !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "process_run.h"
#include "allocation.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action_cancel.h"
#include "refusal_json.h"
#include "stopping.h"
#include "pause.h"
#include "utf8_text.h"
#include "monotonic_clock.h"

#define POLL_MILLISECONDS 10
#define RUN_OUTPUT_GRACE_MILLISECONDS 250
/** A timeout that never ends a run, which runs until it exits by itself. */
#define UNBOUNDED_MILLISECONDS 0u

#if defined(_WIN32)
#include <windows.h>

#include "wide_path.h"
#include "windows_process.h"
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "group_watcher.h"

extern char **environ;
#endif

/**
 * What a run collected of the stream it takes: its first bytes, or with `keep_last` its last, `cut` once bytes before
 * them were dropped.
 */
typedef struct run_output {
    char bytes[RUNTIME_RUN_OUTPUT_LIMIT + 1];
    size_t length;
    int keep_last;
    int cut;
} run_output;

#define NOT_TEXT_ENVIRONMENT "its environment holds a variable whose value is no text"

static char *problem_of(const char *executable, const char *reason) {
    const char *parts[4] = {"could not run ", executable, ": ", reason};
    return spisor_joined_text(parts, 4);
}

static void keep_last(run_output *collected, const char *bytes, size_t length) {
    if (length > RUNTIME_RUN_OUTPUT_LIMIT) {
        bytes += length - RUNTIME_RUN_OUTPUT_LIMIT;
        length = RUNTIME_RUN_OUTPUT_LIMIT;
        collected->cut = 1;
    }
    size_t overflow = collected->length + length > RUNTIME_RUN_OUTPUT_LIMIT
                          ? collected->length + length - RUNTIME_RUN_OUTPUT_LIMIT
                          : 0;
    if (overflow > 0) {
        memmove(collected->bytes, collected->bytes + overflow, collected->length - overflow);
        collected->length -= overflow;
        collected->cut = 1;
    }
    memcpy(collected->bytes + collected->length, bytes, length);
    collected->length += length;
}

static void keep(run_output *collected, const char *bytes, size_t length) {
    if (collected->keep_last) {
        keep_last(collected, bytes, length);
        return;
    }
    size_t room = RUNTIME_RUN_OUTPUT_LIMIT - collected->length;
    size_t kept = length < room ? length : room;
    memcpy(collected->bytes + collected->length, bytes, kept);
    collected->length += kept;
}

static int answer_output(const run_output *collected, char **output) {
    if (output == NULL) {
        return 1;
    }
    if (collected->keep_last) {
        *output = runtime_utf8_text(collected->bytes, collected->length, collected->cut);
        return *output != NULL;
    }
    *output = spisor_memory_allocate(collected->length + 1);
    if (*output == NULL) {
        return 0;
    }
    memcpy(*output, collected->bytes, collected->length);
    (*output)[collected->length] = 0;
    return 1;
}

static int is_text_environment(const cJSON *environment) {
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        if (!cJSON_IsString(variable)) {
            return 0;
        }
    }
    return 1;
}

#if defined(_WIN32)

/**
 * The handles a run hands its child: the null device, and the write end of the output pipe when one is taken, as its
 * standard error when `errors_captured`, else as its standard output; and the `environment` block that replaces the
 * caller's, NULL to inherit it.
 */
typedef struct windows_run {
    HANDLE null;
    HANDLE input;
    HANDLE secrets;
    HANDLE output_read;
    HANDLE output_write;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes;
    HANDLE inherited[3];
    int errors_captured;
    wchar_t *environment;
    int out_of_memory;
    runtime_processes_cancel *cancel;
    HANDLE job;
    int stopped;
    int cancelled;
    download_cancel *stop;
} windows_run;

static int open_output_pipe(windows_run *run) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    if (!CreatePipe(&run->output_read, &run->output_write, &inherited, 0)) {
        run->output_read = NULL;
        run->output_write = NULL;
        return 0;
    }
    return SetHandleInformation(run->output_read, HANDLE_FLAG_INHERIT, 0) != 0;
}

static int prepare(windows_run *run, int capture, HANDLE secrets) {
    DWORD inherited = 1;
    memset(run, 0, sizeof *run);
    run->secrets = secrets;
    run->null = spisor_windows_null_device();
    if (run->null == INVALID_HANDLE_VALUE || (capture && !open_output_pipe(run))) {
        return 0;
    }
    run->inherited[0] = run->null;
    if (capture) {
        run->inherited[inherited++] = run->output_write;
    }
    if (secrets != NULL) {
        run->inherited[inherited++] = secrets;
    }
    run->attributes = spisor_windows_handle_list(run->inherited, inherited);
    run->out_of_memory = run->attributes == NULL;
    return run->attributes != NULL;
}

/** The file opened for a child to inherit, or INVALID_HANDLE_VALUE, with *out_of_memory set when memory ran out. */
static HANDLE inherited_file(const char *path, DWORD access, DWORD disposition, int *out_of_memory) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    wchar_t *wide = spisor_wide_path(path);
    *out_of_memory = *out_of_memory || wide == NULL;
    HANDLE file = wide == NULL ? INVALID_HANDLE_VALUE
                               : CreateFileW(wide, access, FILE_SHARE_READ, &inherited, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    spisor_memory_release(wide);
    return file;
}

/** prepare for a run reading the file input as its standard input and writing the file output as its standard output. */
static int prepare_between_files(windows_run *run, const char *input, const char *output) {
    memset(run, 0, sizeof *run);
    run->null = spisor_windows_null_device();
    run->input = inherited_file(input, GENERIC_READ, OPEN_EXISTING, &run->out_of_memory);
    run->output_write = inherited_file(output, GENERIC_WRITE, CREATE_ALWAYS, &run->out_of_memory);
    if (run->null == INVALID_HANDLE_VALUE || run->input == INVALID_HANDLE_VALUE || run->output_write == INVALID_HANDLE_VALUE) {
        return 0;
    }
    run->inherited[0] = run->null;
    run->inherited[1] = run->input;
    run->inherited[2] = run->output_write;
    run->attributes = spisor_windows_handle_list(run->inherited, 3);
    run->out_of_memory = run->attributes == NULL;
    return run->attributes != NULL;
}

static void close_handle(HANDLE *handle) {
    if (*handle != NULL && *handle != INVALID_HANDLE_VALUE) {
        CloseHandle(*handle);
    }
    *handle = NULL;
}

/**
 * A job a descendant may leave by asking to (CREATE_BREAKAWAY_FROM_JOB), as one leaves a process group with setsid, so a
 * host an action starts to outlive it, as processes.hold starts one, does; NULL when none could be made. Its one handle
 * is this process's, never inherited, and every process still in the job ends when it closes: when the run ends, or
 * when this process ends however it ends.
 */
static HANDLE breakaway_job(void) {
    HANDLE job = CreateJobObjectW(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits;
    memset(&limits, 0, sizeof limits);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job != NULL && !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) {
        CloseHandle(job);
        job = NULL;
    }
    return job;
}

/**
 * prepare for a run whose standard error is taken, whose environment is the reported one and whose standard input is
 * its secrets' pipe when it has one, and with a cancel, in a job of its own that the cancel stops whole.
 */
static int prepare_reporting_errors(windows_run *run, const runtime_reported_run *reported) {
    int prepared = prepare(run, 1, reported->secrets == NULL ? NULL : reported->secrets->read_end);
    run->errors_captured = 1;
    run->environment = spisor_windows_environment_block(reported->environment);
    run->out_of_memory = run->out_of_memory || run->environment == NULL;
    run->cancel = reported->cancel;
    run->job = reported->cancel == NULL ? NULL : breakaway_job();
    return prepared && run->environment != NULL && (reported->cancel == NULL || run->job != NULL);
}

static void release(windows_run *run) {
    spisor_memory_release(run->environment);
    run->environment = NULL;
    spisor_windows_free_handle_list(run->attributes);
    close_handle(&run->null);
    close_handle(&run->input);
    close_handle(&run->output_read);
    close_handle(&run->output_write);
    close_handle(&run->job);
}

static int create(const wchar_t *application, wchar_t *line, windows_run *run, PROCESS_INFORMATION *information) {
    STARTUPINFOEXW startup;
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    HANDLE taken = run->output_write != NULL ? run->output_write : run->null;
    DWORD flags = CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
                  (run->environment != NULL ? CREATE_UNICODE_ENVIRONMENT : 0) | (run->job != NULL ? CREATE_SUSPENDED : 0);
    startup.StartupInfo.hStdInput = run->input != NULL ? run->input : run->secrets != NULL ? run->secrets : run->null;
    startup.StartupInfo.hStdOutput = run->errors_captured ? run->null : taken;
    startup.StartupInfo.hStdError = run->errors_captured ? taken : run->null;
    startup.lpAttributeList = run->attributes;
    return spisor_windows_create_process(application, line, TRUE, flags, run->environment, NULL, &startup.StartupInfo,
                                          information);
}

/**
 * Takes the job back from the run's cancel once the child has exited, so a request landing in the output's grace
 * stops nothing of a run that ended by itself.
 */
static void take_job_back(windows_run *run) {
    if (run->job != NULL && run->cancel != NULL) {
        run->stopped = runtime_cancel_detach(run->cancel);
        run->cancel = NULL;
    }
}

/** Reads whatever the pipe holds now, keeping what fits; 0 once its write end is closed everywhere. */
static int drain(HANDLE pipe, run_output *collected) {
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, NULL, 0, NULL, &available, NULL)) {
        return 0;
    }
    char buffer[512];
    while (available > 0) {
        DWORD read = 0;
        if (!ReadFile(pipe, buffer, available < sizeof buffer ? available : sizeof buffer, &read, NULL) || read == 0) {
            return 0;
        }
        keep(collected, buffer, read);
        available -= read;
    }
    return 1;
}

/**
 * 1 with the exit code once process exits within timeout, its output drained meanwhile; 0 after
 * terminating one that did not.
 *
 * @implNote The pipe is drained while the child runs, so a child writing more than the pipe holds never
 * blocks, and for at most RUN_OUTPUT_GRACE_MILLISECONDS after it exits, so a grandchild that inherited
 * the write end, as a node shim's node does, never holds the run open.
 */
static int await_exit(windows_run *run, HANDLE process, unsigned timeout_milliseconds, int64_t *exit_code,
                      run_output *collected) {
    ULONGLONG deadline = timeout_milliseconds == UNBOUNDED_MILLISECONDS ? ULLONG_MAX
                                                                        : GetTickCount64() + timeout_milliseconds;
    ULONGLONG exited_at = 0;
    int open = run->output_read != NULL;
    for (;;) {
        open = open && drain(run->output_read, collected);
        int exited = WaitForSingleObject(process, POLL_MILLISECONDS) == WAIT_OBJECT_0;
        ULONGLONG now = GetTickCount64();
        if (exited && exited_at == 0) {
            take_job_back(run);
        }
        exited_at = exited && exited_at == 0 ? now : exited_at;
        if (exited && (!open || now - exited_at >= RUN_OUTPUT_GRACE_MILLISECONDS || now >= deadline)) {
            break;
        }
        if (!exited && (now >= deadline || runtime_is_stopped(run->stop))) {
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 5000);
            return 0;
        }
    }
    DWORD code = 0;
    int read = GetExitCodeProcess(process, &code) != 0;
    *exit_code = (int64_t)code;
    run->cancelled = run->stopped && read && code == ERROR_CANCELLED;
    return read;
}

/**
 * Puts the suspended child in the run's job, given to its cancel, then lets it run; 0 after stopping a child the job
 * would not take or that could not be resumed.
 *
 * @implNote The child starts suspended so it is in the job before it can start a process of its own, which the job
 * then holds too.
 */
static int join_job(windows_run *run, PROCESS_INFORMATION *information) {
    if (!AssignProcessToJobObject(run->job, information->hProcess)) {
        DWORD error = GetLastError();
        TerminateProcess(information->hProcess, 1);
        WaitForSingleObject(information->hProcess, 5000);
        SetLastError(error);
        return 0;
    }
    runtime_cancel_attach(run->cancel, run->job);
    if (ResumeThread(information->hThread) == (DWORD)-1) {
        DWORD error = GetLastError();
        runtime_cancel_detach(run->cancel);
        TerminateProcess(information->hProcess, 1);
        WaitForSingleObject(information->hProcess, 5000);
        SetLastError(error);
        return 0;
    }
    return 1;
}

static void close_process(PROCESS_INFORMATION *information) {
    CloseHandle(information->hThread);
    CloseHandle(information->hProcess);
}

/** Runs executable with the handles of run, which prepared says were made, answering as runtime_run_to_exit does. */
static int run_prepared(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                        int64_t *exit_code, char **output, char **problem, windows_run *run, int prepared) {
    *problem = NULL;
    wchar_t *application = spisor_wide_path(executable);
    wchar_t *line = spisor_windows_command_line(executable, arguments);
    PROCESS_INFORMATION information = {NULL, NULL, 0, 0};
    run_output collected = {{0}, 0, run->errors_captured, 0};
    int created = application != NULL && line != NULL && prepared && create(application, line, run, &information);
    int started = created && (run->job == NULL || join_job(run, &information));
    DWORD error = started ? ERROR_SUCCESS : GetLastError();
    int out_of_memory = application == NULL || line == NULL || run->out_of_memory;
    int exited = 0;
    if (created && !started) {
        close_process(&information);
    }
    if (started) {
        close_handle(&run->output_write);
        exited = await_exit(run, information.hProcess, timeout_milliseconds, exit_code, &collected);
        take_job_back(run);
        close_process(&information);
    }
    release(run);
    spisor_memory_release(line);
    spisor_memory_release(application);
    if (!started && !out_of_memory) {
        char reason[64];
        snprintf(reason, sizeof reason, "Windows error %lu", (unsigned long)error);
        *problem = problem_of(executable, reason);
    } else if (started && !exited) {
        *problem = problem_of(executable, "it did not exit in time and was stopped");
    }
    return exited && answer_output(&collected, output);
}

int runtime_run_to_exit(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, download_cancel *stop,
                        int *exit_code, char **output, char **problem) {
    windows_run run;
    int64_t code = *exit_code;
    int prepared = prepare(&run, output != NULL, NULL);
    run.stop = stop;
    int ran = run_prepared(executable, arguments, timeout_milliseconds, &code, output, problem, &run, prepared);
    *exit_code = (int)code;
    return ran;
}

int runtime_run_between_files(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                              download_cancel *stop, const char *input, const char *output, int *exit_code, char **problem) {
    windows_run run;
    int64_t code = *exit_code;
    int prepared = prepare_between_files(&run, input, output);
    run.stop = stop;
    int ran = run_prepared(executable, arguments, timeout_milliseconds, &code, NULL, problem, &run, prepared);
    *exit_code = (int)code;
    return ran;
}

int runtime_run_reporting_errors(const runtime_reported_run *reported, int64_t *exit_code, char **errors, int *cancelled,
                                 char **problem) {
    windows_run run;
    *problem = NULL;
    *cancelled = 0;
    if (!is_text_environment(reported->environment)) {
        *problem = problem_of(reported->executable, NOT_TEXT_ENVIRONMENT);
        return 0;
    }
    int prepared = prepare_reporting_errors(&run, reported);
    int ran = run_prepared(reported->executable, reported->arguments, UNBOUNDED_MILLISECONDS, exit_code, errors, problem,
                           &run, prepared);
    *cancelled = run.cancelled;
    return ran;
}

#else

static size_t argument_count(const cJSON *arguments) {
    size_t count = 0;
    for (const cJSON *argument = arguments == NULL ? NULL : arguments->child; argument != NULL; argument = argument->next) {
        count++;
    }
    return count;
}

/**
 * Where a run's standard input comes from and its standard output goes, the null device for NULL; the descriptor the
 * taken pipe becomes, 1 or 2; the `environment` the child gets, NULL for the caller's; and the pipe of `secrets` its
 * standard input is instead, NULL for none.
 */
typedef struct run_files {
    const char *input;
    const char *output;
    int taken_descriptor;
    char **environment;
    runtime_processes_cancel *cancel;
    int stopped;
    int cancelled;
    const runtime_secret_pipe *secrets;
    download_cancel *stop;
} run_files;

/** Adds the action of standard input: the secrets' pipe, else the file, else the null device. */
static int add_input(posix_spawn_file_actions_t *actions, const run_files *files) {
    if (files->secrets != NULL) {
        return posix_spawn_file_actions_adddup2(actions, files->secrets->read_end, 0);
    }
    return posix_spawn_file_actions_addopen(actions, 0, files->input != NULL ? files->input : "/dev/null", O_RDONLY, 0);
}

/** Adds descriptor's action: the pipe's write end when it is the taken one, else file, else the null device. */
static int add_descriptor(posix_spawn_file_actions_t *actions, int descriptor, const int *output_pipe,
                          const run_files *files, const char *file) {
    if (output_pipe != NULL && descriptor == files->taken_descriptor) {
        return posix_spawn_file_actions_adddup2(actions, output_pipe[1], descriptor);
    }
    if (file != NULL) {
        return posix_spawn_file_actions_addopen(actions, descriptor, file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    }
    return posix_spawn_file_actions_addopen(actions, descriptor, "/dev/null", O_WRONLY, 0);
}

/**
 * posix_spawn, with `own_group` the child leading a process group of its own, whose id is its pid.
 *
 * @implNote The parent sets the group too, as the classic race fix does, so a stop sent right after the spawn
 * returns reaches the group whether or not the child has set it yet; its refusal once the child has run is expected.
 */
static int spawn_grouped(pid_t *child, const char *executable, const posix_spawn_file_actions_t *actions, char **list,
                         char **environment, int own_group) {
    posix_spawnattr_t attributes;
    if (!own_group) {
        return posix_spawn(child, executable, actions, NULL, list, environment);
    }
    if (posix_spawnattr_init(&attributes) != 0) {
        return ENOMEM;
    }
    int error = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    error = error != 0 ? error : posix_spawnattr_setpgroup(&attributes, 0);
    error = error != 0 ? error : posix_spawn(child, executable, actions, &attributes, list, environment);
    posix_spawnattr_destroy(&attributes);
    if (error == 0) {
        setpgid(*child, *child);
    }
    return error;
}

static int spawn_silenced(const char *executable, char **list, const int *output_pipe, const run_files *files,
                          pid_t *child) {
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        return ENOMEM;
    }
    int error = add_input(&actions, files);
    error = error != 0 ? error : add_descriptor(&actions, 1, output_pipe, files, files->output);
    error = error != 0 ? error : add_descriptor(&actions, 2, output_pipe, files, NULL);
    if (output_pipe != NULL) {
        error = error != 0 ? error : posix_spawn_file_actions_addclose(&actions, output_pipe[0]);
        if (output_pipe[1] != files->taken_descriptor) {
            error = error != 0 ? error : posix_spawn_file_actions_addclose(&actions, output_pipe[1]);
        }
    }
    char **environment = files->environment != NULL ? files->environment : environ;
    error = error != 0 ? error : spawn_grouped(child, executable, &actions, list, environment, files->cancel != NULL);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

/** Reads whatever descriptor holds within one poll interval, keeping what fits; 0 once it reached its end. */
static int drain(int descriptor, run_output *collected) {
    struct pollfd waiting = {descriptor, POLLIN, 0};
    char buffer[512];
    int ready = poll(&waiting, 1, POLL_MILLISECONDS);
    if (ready <= 0) {
        return ready == 0 || errno == EINTR;
    }
    ssize_t read_now = read(descriptor, buffer, sizeof buffer);
    if (read_now > 0) {
        keep(collected, buffer, (size_t)read_now);
    }
    return read_now > 0 || (read_now < 0 && errno == EINTR);
}

/** Takes the run's group back from its cancel, so no request reaches the group while its child may be reaped. */
static void take_group_back(run_files *files) {
    if (files->cancel != NULL) {
        files->stopped = runtime_cancel_detach(files->cancel) || files->stopped;
    }
}

/** Gives the group back to the cancel while its child still runs; a request made meanwhile stops it at once. */
static void give_group_back(pid_t child, run_files *files) {
    if (files->cancel != NULL) {
        runtime_cancel_attach(files->cancel, child);
    }
}

/** Ends and reaps child, which was not reaped yet, so its id is its own. */
static void stop(pid_t child, run_files *files) {
    int status = 0;
    take_group_back(files);
    files->cancel = NULL;
    kill(child, SIGKILL);
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
}

/**
 * child's pid once it has exited, reaped and its status in *status; 0 while it runs; -1 when it cannot be waited for.
 * Once it is reaped the run counts as cancelled only when the cancel stopped it, as SIGKILL ending it says.
 *
 * @implNote The group is taken back from the cancel before each look and given back while the child runs, so no
 * request ever signals the group of a pid already reaped and perhaps given to another process. WNOWAIT, which would
 * look without reaping, is not used: darwin's waitid is unreliable with it.
 */
static pid_t reap_if_exited(pid_t child, int *status, run_files *files) {
    take_group_back(files);
    pid_t reaped;
    while ((reaped = waitpid(child, status, WNOHANG)) < 0 && errno == EINTR) {
    }
    if (reaped == 0) {
        give_group_back(child, files);
        return 0;
    }
    files->cancel = NULL;
    files->cancelled = reaped == child && files->stopped && WIFSIGNALED(*status) && WTERMSIG(*status) == SIGKILL;
    return reaped;
}

static int exit_code_of(int status) {
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}

/**
 * 1 with the exit code once child exits by the deadline, its output drained meanwhile; 0 after killing
 * one that did not.
 *
 * @implNote The output is drained for at most RUN_OUTPUT_GRACE_MILLISECONDS after the child exits, so a
 * grandchild that inherited the write end, as a node shim's node does, never holds the run open.
 */
static int await_exit(pid_t child, int descriptor, double deadline, int64_t *exit_code, run_output *collected,
                      run_files *files) {
    int open = descriptor >= 0;
    double exited_at = 0;
    for (;;) {
        if (open) {
            open = drain(descriptor, collected);
        } else if (exited_at == 0) {
            runtime_pause_milliseconds(POLL_MILLISECONDS);
        }
        int status = 0;
        pid_t waited = exited_at == 0 ? reap_if_exited(child, &status, files) : child;
        double now = spisor_monotonic_milliseconds();
        if (waited == child && exited_at == 0) {
            *exit_code = exit_code_of(status);
            exited_at = now;
        }
        if (exited_at != 0 && (!open || now - exited_at >= RUN_OUTPUT_GRACE_MILLISECONDS || now >= deadline)) {
            return 1;
        }
        if (exited_at == 0 && waited < 0) {
            return 0;
        }
        if (exited_at == 0 && (now > deadline || runtime_is_stopped(files->stop))) {
            stop(child, files);
            return 0;
        }
    }
}

static char **argument_list(const char *executable, const cJSON *arguments) {
    char **list = spisor_memory_allocate_zeroed(argument_count(arguments) + 2, sizeof *list);
    size_t index = 0;
    if (list != NULL) {
        list[index++] = (char *)executable;
    }
    for (const cJSON *argument = list == NULL || arguments == NULL ? NULL : arguments->child; argument != NULL;
         argument = argument->next) {
        list[index++] = argument->valuestring;
    }
    return list;
}

/**
 * @implNote Both ends close on exec, at once through pipe2 where it exists, so no process another thread
 * starts meanwhile carries either away; the child gets the write end only as its standard output.
 */
static int open_output_pipe(int ends[2]) {
#if defined(__linux__)
    return pipe2(ends, O_CLOEXEC) == 0;
#else
    if (pipe(ends) != 0) {
        return 0;
    }
    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0) {
        close(ends[0]);
        close(ends[1]);
        return 0;
    }
    return 1;
#endif
}

/**
 * Starts the watcher that ends the group of child, which leads one, with this process: 0, or the errno once the group
 * is stopped and its child reaped, since a run whose children could outlive this process is not started.
 */
static int watch_group(pid_t child, runtime_group_watcher *watcher) {
    if (runtime_group_watcher_start(child, watcher)) {
        return 0;
    }
    int error = errno != 0 ? errno : EAGAIN;
    kill(-child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
    return error;
}

static int run_with(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, int64_t *exit_code,
                    char **output, char **problem, run_files *files) {
    *problem = NULL;
    double deadline = timeout_milliseconds == UNBOUNDED_MILLISECONDS
                          ? HUGE_VAL
                          : spisor_monotonic_milliseconds() + timeout_milliseconds;
    int ends[2] = {-1, -1};
    char **list = argument_list(executable, arguments);
    if (list == NULL) {
        return 0;
    }
    if (output != NULL && !open_output_pipe(ends)) {
        *problem = problem_of(executable, strerror(errno));
        spisor_memory_release(list);
        return 0;
    }
    pid_t child = 0;
    int error = spawn_silenced(executable, list, output == NULL ? NULL : ends, files, &child);
    spisor_memory_release(list);
    run_output collected = {{0}, 0, files->taken_descriptor == 2, 0};
    if (ends[1] >= 0) {
        close(ends[1]);
    }
    runtime_group_watcher watcher = {0, -1, 0};
    if (error == 0 && files->cancel != NULL) {
        error = watch_group(child, &watcher);
    }
    if (error == 0 && files->cancel != NULL) {
        runtime_cancel_attach(files->cancel, child);
    }
    int exited = error == 0 && await_exit(child, ends[0], deadline, exit_code, &collected, files);
    runtime_group_watcher_release(&watcher);
    if (ends[0] >= 0) {
        close(ends[0]);
    }
    if (error != 0 && error != ENOMEM) {
        *problem = problem_of(executable, strerror(error));
    } else if (!exited) {
        *problem = problem_of(executable, "it did not exit in time and was stopped");
    }
    return exited && answer_output(&collected, output);
}

int runtime_run_to_exit(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, download_cancel *stop,
                        int *exit_code, char **output, char **problem) {
    run_files silenced = {NULL, NULL, 1, NULL, NULL, 0, 0, NULL, stop};
    int64_t code = *exit_code;
    int ran = run_with(executable, arguments, timeout_milliseconds, &code, output, problem, &silenced);
    *exit_code = (int)code;
    return ran;
}

int runtime_run_between_files(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                              download_cancel *stop, const char *input, const char *output, int *exit_code, char **problem) {
    run_files files = {input, output, 1, NULL, NULL, 0, 0, NULL, stop};
    int64_t code = *exit_code;
    int ran = run_with(executable, arguments, timeout_milliseconds, &code, NULL, problem, &files);
    *exit_code = (int)code;
    return ran;
}

static void free_variables(char **variables) {
    for (size_t index = 0; variables != NULL && variables[index] != NULL; index++) {
        spisor_memory_release(variables[index]);
    }
    spisor_memory_release(variables);
}

/** environment, an object of strings, as NAME=VALUE texts ended by NULL, as posix_spawn takes it; NULL out of memory. */
static char **variables_of(const cJSON *environment) {
    size_t count = 0;
    const cJSON *variable;
    cJSON_ArrayForEach(variable, environment) {
        count++;
    }
    char **variables = spisor_memory_allocate_zeroed(count + 1, sizeof *variables);
    const cJSON *listed = variables == NULL ? NULL : environment;
    size_t index = 0;
    cJSON_ArrayForEach(variable, listed) {
        const char *parts[3] = {variable->string, "=", cJSON_GetStringValue(variable)};
        variables[index] = parts[2] == NULL ? NULL : spisor_joined_text(parts, 3);
        if (variables[index++] == NULL) {
            free_variables(variables);
            return NULL;
        }
    }
    return variables;
}

int runtime_run_reporting_errors(const runtime_reported_run *reported, int64_t *exit_code, char **errors, int *cancelled,
                                 char **problem) {
    *problem = NULL;
    *cancelled = 0;
    if (!is_text_environment(reported->environment)) {
        *problem = problem_of(reported->executable, NOT_TEXT_ENVIRONMENT);
        return 0;
    }
    char **variables = variables_of(reported->environment);
    run_files files = {NULL, NULL, 2, variables, reported->cancel, 0, 0, reported->secrets, NULL};
    int ran = 0;
    if (variables != NULL) {
        ran = run_with(reported->executable, reported->arguments, UNBOUNDED_MILLISECONDS, exit_code, errors, problem,
                       &files);
    }
    *cancelled = files.cancelled;
    free_variables(variables);
    return ran;
}

#endif
