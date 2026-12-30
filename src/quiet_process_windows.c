#include "quiet_process.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "allocation.h"
#include "nameless_file.h"
#include "wide_path.h"
#include "windows_job.h"
#include "windows_process.h"

#define POLL_MILLISECONDS 10
#define OUTPUT_GRACE_MILLISECONDS 250
#define ENDING_MILLISECONDS 5000
/** Room in a stream's pipe, so a child that writes much is not held at every few thousand bytes until the next look. */
#define PIPE_BYTES 65536
#define STREAMS 3

/** One stream that is kept: the end read here, the text it goes to, and how much of it was taken. */
typedef struct kept_stream {
    HANDLE read_end;
    spisor_quiet_text *text;
    uint64_t taken;
} kept_stream;

/** What a run hands its child and holds until it ended. */
typedef struct windows_run {
    const spisor_quiet_run *asked;
    HANDLE null;
    HANDLE input;
    HANDLE output;
    HANDLE errors;
    kept_stream kept[2];
    wchar_t *application;
    wchar_t *line;
    wchar_t *directory;
    wchar_t *environment;
    HANDLE inherited[STREAMS];
    LPPROC_THREAD_ATTRIBUTE_LIST attributes;
    spisor_windows_job job;
    spisor_process_stop *stop;
    int is_stopped;
    ULONGLONG ending_until;
    int may_still_run;
    int has_no_file;
    int is_out_of_memory;
} windows_run;

static void close_handle(HANDLE *handle) {
    if (*handle != NULL && *handle != INVALID_HANDLE_VALUE) {
        CloseHandle(*handle);
    }
    *handle = NULL;
}

static int is_open(HANDLE handle) {
    return handle != NULL && handle != INVALID_HANDLE_VALUE;
}

/** Whether what is kept goes through files, which take what is written once nobody reads it, and not through pipes. */
static int is_in_files(const windows_run *run) {
    return run->asked->is_left != NULL;
}

static int open_kept_file(windows_run *run, kept_stream *kept, HANDLE *write_end) {
    unsigned long error = ERROR_SUCCESS;
    int is_opened = spisor_open_nameless_file(write_end, &kept->read_end, &error);
    run->has_no_file = !is_opened && spisor_is_nameless_file_refused_by_folder(error);
    SetLastError(error);
    return is_opened;
}

/** Opens a pipe or a file the child writes *write_end of, for text; 1 also for no text. */
static int open_kept(windows_run *run, kept_stream *kept, spisor_quiet_text *text, HANDLE *write_end) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    if (text == NULL) {
        return 1;
    }
    kept->text = text;
    if (is_in_files(run)) {
        return open_kept_file(run, kept, write_end);
    }
    if (!CreatePipe(&kept->read_end, write_end, &inherited, PIPE_BYTES)) {
        kept->read_end = NULL;
        *write_end = NULL;
        return 0;
    }
    return SetHandleInformation(kept->read_end, HANDLE_FLAG_INHERIT, 0) != 0;
}

/** Opens the file at path for a child to inherit; 1 also for no path. */
static int open_file(windows_run *run, const char *path, DWORD access, DWORD disposition, HANDLE *file) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    if (path == NULL) {
        return 1;
    }
    wchar_t *wide = spisor_wide_path(path);
    run->is_out_of_memory = run->is_out_of_memory || wide == NULL;
    *file = wide == NULL ? NULL
                         : CreateFileW(wide, access, FILE_SHARE_READ, &inherited, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD error = GetLastError();
    spisor_memory_release(wide);
    SetLastError(error);
    return is_open(*file);
}

/**
 * The handle list of the three streams, each handle once.
 *
 * @implNote The list points at the handles it was given, so they stay where they are until the child was created.
 */
static int list_streams(windows_run *run) {
    HANDLE streams[STREAMS] = {run->input, run->output, run->errors};
    DWORD count = 0;
    for (int index = 0; index < STREAMS; index++) {
        int is_listed = 0;
        for (DWORD seen = 0; seen < count; seen++) {
            is_listed = is_listed || run->inherited[seen] == streams[index];
        }
        if (!is_listed) {
            run->inherited[count++] = streams[index];
        }
    }
    run->attributes = spisor_windows_handle_list(run->inherited, count);
    run->is_out_of_memory = run->is_out_of_memory || run->attributes == NULL;
    return run->attributes != NULL;
}

static int open_streams(windows_run *run) {
    const spisor_quiet_run *asked = run->asked;
    run->null = spisor_windows_null_device();
    if (!is_open(run->null) || !open_kept(run, &run->kept[0], asked->output, &run->output) ||
        !open_kept(run, &run->kept[1], asked->errors, &run->errors) ||
        !open_file(run, asked->input_path, GENERIC_READ, OPEN_EXISTING, &run->input) ||
        !open_file(run, asked->output_path, GENERIC_WRITE, CREATE_ALWAYS, &run->output)) {
        return 0;
    }
    run->input = asked->input != NULL ? *asked->input : run->input == NULL ? run->null : run->input;
    run->output = run->output == NULL ? run->null : run->output;
    run->errors = run->errors == NULL ? run->null : run->errors;
    return list_streams(run);
}

static int write_command(windows_run *run) {
    const spisor_quiet_run *asked = run->asked;
    int is_whole_line = asked->line != NULL;
    run->application = is_whole_line ? NULL : spisor_wide_path(asked->executable);
    run->line = is_whole_line ? NULL : spisor_windows_command_line(asked->executable, asked->arguments);
    run->directory = asked->directory == NULL ? NULL : spisor_wide_path(asked->directory);
    run->environment = asked->environment == NULL ? NULL : spisor_windows_environment_block(asked->environment);
    int written = (is_whole_line || (run->application != NULL && run->line != NULL)) &&
                  (asked->directory == NULL || run->directory != NULL) &&
                  (asked->environment == NULL || run->environment != NULL);
    run->is_out_of_memory = run->is_out_of_memory || !written;
    return written;
}

static int prepare(windows_run *run) {
    if (!write_command(run) || !open_streams(run)) {
        return 0;
    }
    if (run->stop != NULL || run->asked->is_grouped) {
        return spisor_windows_job_open(&run->job);
    }
    return 1;
}

/** Closes this process's ends of what the child writes to, so a pipe ends with the last process that holds it. */
static void close_child_ends(windows_run *run) {
    if (run->output != run->null) {
        close_handle(&run->output);
    }
    if (run->errors != run->null) {
        close_handle(&run->errors);
    }
}

static void release(windows_run *run) {
    spisor_memory_release(run->application);
    spisor_memory_release(run->line);
    spisor_memory_release(run->directory);
    spisor_memory_release(run->environment);
    if (run->attributes != NULL) {
        spisor_windows_free_handle_list(run->attributes);
    }
    close_child_ends(run);
    if (run->asked->input == NULL && run->input != run->null) {
        close_handle(&run->input);
    }
    close_handle(&run->null);
    close_handle(&run->kept[0].read_end);
    close_handle(&run->kept[1].read_end);
    spisor_windows_job_close(&run->job);
}

static int create(windows_run *run, PROCESS_INFORMATION *information) {
    STARTUPINFOEXW startup;
    memset(&startup, 0, sizeof startup);
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = run->input;
    startup.StartupInfo.hStdOutput = run->output;
    startup.StartupInfo.hStdError = run->errors;
    startup.lpAttributeList = run->attributes;
    DWORD flags = CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT |
                  (run->environment != NULL ? CREATE_UNICODE_ENVIRONMENT : 0) |
                  (run->job.handle != NULL ? CREATE_SUSPENDED : 0);
    wchar_t *line = run->asked->line != NULL ? run->asked->line : run->line;
    return spisor_windows_create_process(run->application, line, TRUE, flags, run->environment, run->directory,
                                         &startup.StartupInfo, information);
}

/** Takes the job back from the stop, so a request landing in the output's grace stops nothing of a run that ended. */
static void take_job_back(windows_run *run) {
    if (run->stop != NULL) {
        run->is_stopped = spisor_process_stop_detach(run->stop);
        run->stop = NULL;
    }
}

/** Until when the run waits for what it ends, the same however often it is asked. */
static ULONGLONG ending_until(windows_run *run) {
    if (run->ending_until == 0) {
        run->ending_until = GetTickCount64() + ENDING_MILLISECONDS;
    }
    return run->ending_until;
}

/** Ends process: 1 once it has ended, 0 when the system holds it for longer than the run waits. */
static int end_process(windows_run *run, HANDLE process) {
    ULONGLONG until = ending_until(run);
    ULONGLONG now = GetTickCount64();
    TerminateProcess(process, 1);
    return WaitForSingleObject(process, now < until ? (DWORD)(until - now) : 0) == WAIT_OBJECT_0;
}

/**
 * Puts the suspended child in the run's job, given to its stop, then lets it run; 0 with the last error after ending a
 * child the job would not take or that could not be resumed.
 *
 * @implNote The child starts suspended so it is in the job before it can start a process of its own, which the job
 * then holds too.
 */
static int join_job(windows_run *run, PROCESS_INFORMATION *information) {
    int is_running = AssignProcessToJobObject(run->job.handle, information->hProcess) != 0;
    if (is_running) {
        if (run->stop != NULL) {
            spisor_process_stop_attach(run->stop, &run->job);
        }
        is_running = ResumeThread(information->hThread) != (DWORD)-1;
    }
    if (!is_running) {
        DWORD error = GetLastError();
        take_job_back(run);
        run->may_still_run = !end_process(run, information->hProcess);
        SetLastError(error);
    }
    return is_running;
}

/** How much of the stream is there to be taken; 0 once the write end of its pipe is closed everywhere. */
static int find_available(const windows_run *run, const kept_stream *kept, uint64_t *available) {
    DWORD in_pipe = 0;
    if (is_in_files(run)) {
        uint64_t written = spisor_nameless_file_bytes(kept->read_end);
        *available = written > kept->taken ? written - kept->taken : 0;
        return 1;
    }
    int is_open_still = PeekNamedPipe(kept->read_end, NULL, 0, NULL, &in_pipe, NULL) != 0;
    *available = in_pipe;
    return is_open_still;
}

/** Takes whatever the stream holds now, how much of it in *taken; closes it once nothing more can come. */
static void drain(const windows_run *run, kept_stream *kept, size_t *taken) {
    uint64_t available = 0;
    char buffer[4096];
    if (kept->read_end == NULL) {
        return;
    }
    if (!find_available(run, kept, &available)) {
        close_handle(&kept->read_end);
        return;
    }
    while (available > 0) {
        DWORD read = 0;
        if (!ReadFile(kept->read_end, buffer, available < sizeof buffer ? (DWORD)available : (DWORD)sizeof buffer, &read, NULL) ||
            read == 0) {
            close_handle(&kept->read_end);
            return;
        }
        spisor_quiet_text_take(kept->text, buffer, read);
        kept->taken += read;
        available -= read;
        *taken += read;
    }
}

static int is_too_much(const kept_stream *kept) {
    return kept->text != NULL && kept->taken > kept->text->most_bytes + SPISOR_QUIET_MOST_UNKEPT_BYTES;
}

/** Whether a file of the run holds more than anybody reads. */
static int wrote_too_much(const windows_run *run) {
    return is_in_files(run) && (is_too_much(&run->kept[0]) || is_too_much(&run->kept[1]));
}

static int is_given_up(const spisor_quiet_run *asked) {
    return asked->is_given_up != NULL && asked->is_given_up(asked->given_up_by);
}

static int is_left(const spisor_quiet_run *asked) {
    return asked->is_left != NULL && asked->is_left(asked->left_by);
}

/** Whether the child is waited for no longer: a stopped one for as long as it may take to end, any other until deadline. */
static int is_time_up(windows_run *run, ULONGLONG now, ULONGLONG deadline) {
    if (run->stop != NULL && spisor_process_stop_has_stopped(run->stop)) {
        return now >= ending_until(run);
    }
    return now >= deadline || is_given_up(run->asked) || is_left(run->asked) || wrote_too_much(run);
}

/**
 * Waits until process ended or its time is up, what it writes taken meanwhile: whether it ended.
 *
 * @implNote The streams are taken once more after the end was seen, however late that was: what was written between the
 * last look and the end would be missing from an answer that looks whole.
 */
static int await_end(windows_run *run, HANDLE process) {
    ULONGLONG most = run->asked->most_milliseconds;
    ULONGLONG deadline = most == 0 ? ULLONG_MAX : GetTickCount64() + most;
    ULONGLONG ended_at = 0;
    int has_ended = 0;
    for (;;) {
        size_t taken = 0;
        drain(run, &run->kept[0], &taken);
        drain(run, &run->kept[1], &taken);
        ULONGLONG now = GetTickCount64();
        if (has_ended) {
            int is_silent = run->kept[0].read_end == NULL && run->kept[1].read_end == NULL;
            if (is_silent || is_in_files(run) || now - ended_at >= OUTPUT_GRACE_MILLISECONDS || now >= deadline) {
                return 1;
            }
            Sleep(taken > 0 ? 0 : POLL_MILLISECONDS);
        } else if (WaitForSingleObject(process, taken > 0 ? 0 : POLL_MILLISECONDS) == WAIT_OBJECT_0) {
            take_job_back(run);
            has_ended = 1;
            ended_at = GetTickCount64();
        } else if (is_time_up(run, now, deadline)) {
            return 0;
        }
    }
}

/** The end of a child that was started. */
static spisor_quiet_end end_of(windows_run *run, HANDLE process) {
    spisor_quiet_end end = {SPISOR_QUIET_TIMED_OUT, 0, 0, 0};
    DWORD code = 0;
    if (!await_end(run, process)) {
        take_job_back(run);
        if (!run->is_stopped && is_left(run->asked)) {
            end.outcome = SPISOR_QUIET_LEFT;
            return end;
        }
        end.outcome = run->is_stopped       ? SPISOR_QUIET_STOPPED
                      : wrote_too_much(run) ? SPISOR_QUIET_WROTE_TOO_MUCH
                                            : SPISOR_QUIET_TIMED_OUT;
        end.exit_code = run->is_stopped ? spisor_process_stop_exit_code() : 0;
        end.may_still_run = run->job.handle == NULL && !end_process(run, process);
        return end;
    }
    if (!GetExitCodeProcess(process, &code)) {
        end.outcome = SPISOR_QUIET_LOST;
        return end;
    }
    end.exit_code = (int64_t)code;
    end.outcome = run->is_stopped && code == ERROR_CANCELLED ? SPISOR_QUIET_STOPPED : SPISOR_QUIET_ENDED;
    return end;
}

/** Ends what runs in the job, or lets it go when the child was left, or ended by itself and the run leaves the rest. */
static void end_rest(windows_run *run, spisor_quiet_end *end) {
    int goes_on = end->outcome == SPISOR_QUIET_LEFT || (end->outcome == SPISOR_QUIET_ENDED && run->asked->leaves_rest);
    if (run->job.handle != NULL && goes_on) {
        spisor_windows_job_let_go(&run->job);
    } else if (run->job.handle != NULL && !spisor_windows_job_end(&run->job, ending_until(run))) {
        end->may_still_run = 1;
    }
}

static spisor_quiet_end run_prepared(windows_run *run) {
    spisor_quiet_end end = {SPISOR_QUIET_NOT_STARTED, 0, 0, 0};
    PROCESS_INFORMATION information = {NULL, NULL, 0, 0};
    int is_running = create(run, &information) && (run->job.handle == NULL || join_job(run, &information));
    end.error = is_running ? ERROR_SUCCESS : GetLastError();
    end.may_still_run = run->may_still_run;
    close_handle(&information.hThread);
    close_child_ends(run);
    if (is_running) {
        end = end_of(run, information.hProcess);
        end_rest(run, &end);
    }
    close_handle(&information.hProcess);
    return end;
}

spisor_quiet_end spisor_run_quietly(const spisor_quiet_run *asked) {
    windows_run run;
    memset(&run, 0, sizeof run);
    run.asked = asked;
    run.stop = asked->stop;
    spisor_quiet_end end = {SPISOR_QUIET_NOT_STARTED, 0, 0, 0};
    if (prepare(&run)) {
        end = run_prepared(&run);
    } else {
        end.error = GetLastError();
        end.outcome = run.has_no_file ? SPISOR_QUIET_NO_FILE : SPISOR_QUIET_NOT_STARTED;
    }
    int is_out_of_memory = run.is_out_of_memory;
    release(&run);
    int is_output_ended = spisor_quiet_text_end(asked->output);
    int is_errors_ended = spisor_quiet_text_end(asked->errors);
    if (!is_output_ended || !is_errors_ended || is_out_of_memory) {
        end.outcome = SPISOR_QUIET_OUT_OF_MEMORY;
    }
    return end;
}

void spisor_quiet_reason(const spisor_quiet_end *end, char reason[SPISOR_QUIET_REASON_BYTES]) {
    const char *said = end->outcome == SPISOR_QUIET_TIMED_OUT ? "it did not exit in time and was stopped"
                       : end->outcome == SPISOR_QUIET_STOPPED ? "it was stopped"
                       : end->outcome == SPISOR_QUIET_LEFT    ? SPISOR_QUIET_GOES_ON
                       : end->outcome == SPISOR_QUIET_WROTE_TOO_MUCH ? SPISOR_QUIET_TOO_MUCH
                                                              : "Windows did not say how it ended";
    const char *behind = end->may_still_run ? SPISOR_QUIET_MAY_STILL_RUN : "";
    if (end->outcome == SPISOR_QUIET_NOT_STARTED || end->outcome == SPISOR_QUIET_NO_FILE) {
        snprintf(reason, SPISOR_QUIET_REASON_BYTES, "Windows error %lu%s", end->error, behind);
    } else {
        snprintf(reason, SPISOR_QUIET_REASON_BYTES, "%s%s", said, behind);
    }
}
