#if defined(__linux__)
#define _GNU_SOURCE
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "quiet_process.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "allocation.h"
#include "argument_vector.h"
#include "group_end.h"
#include "group_watcher.h"
#include "late_reap.h"
#include "monotonic_clock.h"
#include "nameless_file.h"
#include "spawn_posix.h"

#define POLL_MILLISECONDS 10
#define OUTPUT_GRACE_MILLISECONDS 250
/** More than a pipe holds, so what a child wrote before it ended is within it. */
#define REST_BYTES (1024 * 1024)

extern char **environ;

/**
 * One stream that is kept: the end read here, -1 once it ended, the end the child writes, the text it goes to, and how
 * much of it was taken.
 */
typedef struct kept_stream {
    int read_end;
    int write_end;
    spisor_quiet_text *text;
    uint64_t taken;
} kept_stream;

typedef struct posix_run {
    const spisor_quiet_run *asked;
    kept_stream kept[2];
    spisor_process_stop *stop;
    int is_grouped;
    int is_stopped;
    double ending_until;
    int may_still_run;
    int has_no_file;
    pid_t child;
    spisor_group_watcher watcher;
} posix_run;

/**
 * @implNote Both ends close on exec, at once through pipe2 where it exists, so no process another thread
 * starts meanwhile carries either away; the child gets the write end only as its standard stream.
 */
static int open_pipe(int ends[2]) {
#if defined(__linux__)
    return pipe2(ends, O_CLOEXEC) == 0 ? 0 : errno;
#else
    if (pipe(ends) != 0) {
        return errno;
    }
    if (fcntl(ends[0], F_SETFD, FD_CLOEXEC) != 0 || fcntl(ends[1], F_SETFD, FD_CLOEXEC) != 0) {
        int error = errno;
        close(ends[0]);
        close(ends[1]);
        return error;
    }
    return 0;
#endif
}

/** Whether what is kept goes through files, which take what is written once nobody reads it, and not through pipes. */
static int is_in_files(const posix_run *run) {
    return run->asked->is_left != NULL;
}

static int open_file_ends(posix_run *run, int ends[2]) {
    unsigned long error = 0;
    if (spisor_open_nameless_file(&ends[1], &ends[0], &error)) {
        return 0;
    }
    run->has_no_file = spisor_is_nameless_file_refused_by_folder(error);
    return (int)error;
}

/** Opens the pipe or the file of a stream that is kept; 0, also for no text, or the errno. */
static int open_kept(posix_run *run, kept_stream *kept, spisor_quiet_text *text) {
    int ends[2] = {-1, -1};
    int error = text == NULL ? 0 : is_in_files(run) ? open_file_ends(run, ends) : open_pipe(ends);
    kept->text = text;
    kept->read_end = error == 0 ? ends[0] : -1;
    kept->write_end = error == 0 ? ends[1] : -1;
    return error;
}

static void close_end(int *end) {
    if (*end >= 0) {
        close(*end);
    }
    *end = -1;
}

/** Adds the action of standard input: the open stream, else the file, else the null device. */
static int add_input(posix_spawn_file_actions_t *actions, const spisor_quiet_run *asked) {
    if (asked->input != NULL) {
        return posix_spawn_file_actions_adddup2(actions, *asked->input, STDIN_FILENO);
    }
    const char *path = asked->input_path != NULL ? asked->input_path : "/dev/null";
    return posix_spawn_file_actions_addopen(actions, STDIN_FILENO, path, O_RDONLY, 0);
}

/** Adds the action of an output stream: its pipe when it is kept, else the file, else the null device. */
static int add_output(posix_spawn_file_actions_t *actions, int descriptor, const kept_stream *kept, const char *path) {
    if (kept->write_end >= 0) {
        return posix_spawn_file_actions_adddup2(actions, kept->write_end, descriptor);
    }
    if (path != NULL) {
        return posix_spawn_file_actions_addopen(actions, descriptor, path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    }
    return posix_spawn_file_actions_addopen(actions, descriptor, "/dev/null", O_WRONLY, 0);
}

static int add_directory(posix_spawn_file_actions_t *actions, const char *directory) {
    return directory == NULL ? 0 : spisor_spawn_in(actions, directory);
}

/**
 * spisor_spawn, a grouped child leading a process group of its own, whose id is its pid; 0 or the errno.
 *
 * @implNote The parent sets the group too, as the classic race fix does, so a stop sent right after the spawn
 * returns reaches the group whether or not the child has set it yet; its refusal once the child has run is expected.
 */
static int spawn_with(posix_run *run, const posix_spawn_file_actions_t *actions, char **arguments, char **environment) {
    int error = spisor_spawn(&run->child, run->asked->executable, actions, run->is_grouped, arguments, environment);
    if (error == 0 && run->is_grouped) {
        setpgid(run->child, run->child);
    }
    return error;
}

/** @implNote The files are opened before the folder is changed, so each path goes by this process's own folder. */
static int spawn_streams(posix_run *run, char **arguments, char **environment) {
    const spisor_quiet_run *asked = run->asked;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        return ENOMEM;
    }
    int error = add_input(&actions, asked);
    error = error != 0 ? error : add_output(&actions, STDOUT_FILENO, &run->kept[0], asked->output_path);
    error = error != 0 ? error : add_output(&actions, STDERR_FILENO, &run->kept[1], NULL);
    error = error != 0 ? error : add_directory(&actions, asked->directory);
    error = error != 0 ? error : spawn_with(run, &actions, arguments, environment);
    posix_spawn_file_actions_destroy(&actions);
    return error;
}

static int spawn_child(posix_run *run) {
    const cJSON *given = run->asked->environment;
    char **arguments = spisor_argument_vector(run->asked->executable, run->asked->arguments);
    char **environment = given == NULL ? NULL : spisor_environment_vector(given);
    int is_ready = arguments != NULL && (given == NULL || environment != NULL);
    int error = is_ready ? spawn_streams(run, arguments, given == NULL ? environ : environment) : ENOMEM;
    spisor_free_environment_vector(environment);
    spisor_memory_release(arguments);
    return error;
}

/** Until when the run waits for what it ends, the same however often it is asked. */
static double ending_until(posix_run *run) {
    if (run->ending_until == 0) {
        run->ending_until = spisor_monotonic_milliseconds() + SPISOR_ENDING_MILLISECONDS;
    }
    return run->ending_until;
}

/**
 * Starts the watcher that ends the child's group with this process, then hands the group to the stop: 0, or the errno
 * once the group is ended and its child reaped, since a run whose children could outlive this process is not started.
 */
static int hold_group(posix_run *run) {
    if (!run->is_grouped) {
        return 0;
    }
    errno = 0;
    if (!spisor_group_watcher_start(run->child, &run->watcher)) {
        int error = errno != 0 ? errno : EAGAIN;
        run->may_still_run = !spisor_group_end(run->child, run->child, ending_until(run));
        return error;
    }
    if (run->stop != NULL) {
        spisor_process_stop_attach(run->stop, run->child);
    }
    return 0;
}

/** Takes the group back from the stop, so no request reaches the group while its child may be reaped. */
static void take_group_back(posix_run *run) {
    if (run->stop != NULL) {
        run->is_stopped = spisor_process_stop_detach(run->stop) || run->is_stopped;
    }
}

/** Gives the group back while its child still runs; a request made meanwhile stops it at once. */
static void give_group_back(posix_run *run) {
    if (run->stop != NULL) {
        spisor_process_stop_attach(run->stop, run->child);
    }
}

/**
 * Ends and reaps the child, which was not reaped yet, so its id is its own, and with it what is in its group; 0 when the
 * system holds the child for longer than the run waits.
 */
static int end_child(posix_run *run) {
    take_group_back(run);
    run->stop = NULL;
    kill(run->is_grouped ? -run->child : run->child, SIGKILL);
    return spisor_reap_by(run->child, ending_until(run));
}

/**
 * The child's pid once it ended, reaped and its status in *status; 0 while it runs; -1 when it cannot be waited for.
 *
 * @implNote The group is taken back from the stop before each look and given back while the child runs, so no
 * request ever signals the group of a pid already reaped and perhaps given to another process. WNOWAIT, which would
 * look without reaping, is not used: darwin's waitid is unreliable with it.
 */
static pid_t reap_if_ended(posix_run *run, int *status) {
    pid_t reaped;
    take_group_back(run);
    while ((reaped = waitpid(run->child, status, WNOHANG)) < 0 && errno == EINTR) {
    }
    if (reaped == 0) {
        give_group_back(run);
    } else {
        run->stop = NULL;
    }
    return reaped;
}

/** Takes what one read gives of the stream, which is closed at its end; how much. */
static size_t drain(kept_stream *kept) {
    char buffer[4096];
    ssize_t read_now = read(kept->read_end, buffer, sizeof buffer);
    if (read_now > 0) {
        spisor_quiet_text_take(kept->text, buffer, (size_t)read_now);
        kept->taken += (uint64_t)read_now;
        return (size_t)read_now;
    }
    if (read_now == 0 || errno != EINTR) {
        close_end(&kept->read_end);
    }
    return 0;
}

/** Takes what the file of a stream held as this was called, also while more is written; how much. */
static size_t take_file(kept_stream *kept) {
    uint64_t end = kept->read_end < 0 ? 0 : spisor_nameless_file_bytes(kept->read_end);
    size_t taken = 0;
    while (kept->read_end >= 0 && kept->taken < end) {
        taken += drain(kept);
    }
    return taken;
}

/** @implNote No system says when a regular file grew, so one that did not is looked at again after a pause. */
static size_t take_files(posix_run *run, int milliseconds) {
    size_t taken = take_file(&run->kept[0]);
    taken += take_file(&run->kept[1]);
    if (taken == 0) {
        poll(NULL, 0, milliseconds);
    }
    return taken;
}

/** Takes what the kept streams hold, waiting milliseconds at most for it; how much. */
static size_t take_streams(posix_run *run, int milliseconds) {
    if (is_in_files(run)) {
        return take_files(run, milliseconds);
    }
    struct pollfd waiting[2] = {{run->kept[0].read_end, POLLIN, 0}, {run->kept[1].read_end, POLLIN, 0}};
    size_t taken = 0;
    int ready;
    while ((ready = poll(waiting, 2, milliseconds)) < 0 && errno == EINTR) {
    }
    for (int index = 0; ready > 0 && index < 2; index++) {
        if (waiting[index].revents != 0) {
            taken += drain(&run->kept[index]);
        }
    }
    return taken;
}

static int is_silent(const posix_run *run) {
    return run->kept[0].read_end < 0 && run->kept[1].read_end < 0;
}

/**
 * Takes all that a child that ended has written, then waits for what others still write, for no longer than the grace or
 * until deadline.
 *
 * @implNote What is there is taken however late the end was seen, as after this process was stopped for a while: an
 * answer that lacks a part would look whole.
 */
static void take_rest(posix_run *run, double deadline) {
    if (is_in_files(run)) {
        take_files(run, 0);
        return;
    }
    double grace = spisor_monotonic_milliseconds() + OUTPUT_GRACE_MILLISECONDS;
    double until = grace < deadline ? grace : deadline;
    size_t rest = 0;
    size_t taken = 0;
    do {
        taken = take_streams(run, 0);
        rest += taken;
    } while (!is_silent(run) && taken > 0 && rest < REST_BYTES);
    while (!is_silent(run) && spisor_monotonic_milliseconds() < until) {
        take_streams(run, POLL_MILLISECONDS);
    }
}

static spisor_quiet_end end_of_status(const posix_run *run, int status) {
    int ended_by = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    spisor_quiet_end end = {SPISOR_QUIET_ENDED, WIFEXITED(status) ? WEXITSTATUS(status) : 128 + ended_by, 0, 0};
    if (run->is_stopped && ended_by == SIGKILL) {
        end.outcome = SPISOR_QUIET_STOPPED;
    }
    return end;
}

static int is_too_much(const kept_stream *kept) {
    return kept->text != NULL && kept->taken > kept->text->most_bytes + SPISOR_QUIET_MOST_UNKEPT_BYTES;
}

/** Whether a file of the run holds more than anybody reads. */
static int wrote_too_much(const posix_run *run) {
    return is_in_files(run) && (is_too_much(&run->kept[0]) || is_too_much(&run->kept[1]));
}

static int is_given_up(const spisor_quiet_run *asked) {
    return asked->is_given_up != NULL && asked->is_given_up(asked->given_up_by);
}

static int is_left(const spisor_quiet_run *asked) {
    return asked->is_left != NULL && asked->is_left(asked->left_by);
}

/** Whether the child is waited for no longer: a stopped one for as long as it may take to end, any other until deadline. */
static int is_time_up(posix_run *run, double deadline) {
    double now = spisor_monotonic_milliseconds();
    return run->is_stopped ? now >= ending_until(run)
                           : now > deadline || is_given_up(run->asked) || is_left(run->asked) || wrote_too_much(run);
}

/** Waits no longer for the child, which is reaped once it ends. */
static void leave_child(posix_run *run) {
    take_group_back(run);
    run->stop = NULL;
    spisor_reap_by(run->child, 0);
}

static spisor_quiet_end await_end(posix_run *run) {
    unsigned most = run->asked->most_milliseconds;
    double deadline = most == 0 ? HUGE_VAL : spisor_monotonic_milliseconds() + most;
    spisor_quiet_end end = {SPISOR_QUIET_TIMED_OUT, 0, 0, 0};
    for (;;) {
        int status = 0;
        take_streams(run, POLL_MILLISECONDS);
        pid_t reaped = reap_if_ended(run, &status);
        if (reaped > 0) {
            take_rest(run, deadline);
            return end_of_status(run, status);
        }
        if (reaped < 0) {
            end.outcome = SPISOR_QUIET_LOST;
            return end;
        }
        if (is_time_up(run, deadline) && !run->is_stopped && is_left(run->asked)) {
            leave_child(run);
            end.outcome = SPISOR_QUIET_LEFT;
            return end;
        }
        if (is_time_up(run, deadline)) {
            end.outcome = run->is_stopped       ? SPISOR_QUIET_STOPPED
                          : wrote_too_much(run) ? SPISOR_QUIET_WROTE_TOO_MUCH
                                                : SPISOR_QUIET_TIMED_OUT;
            end.exit_code = run->is_stopped ? spisor_process_stop_exit_code() : 0;
            end.may_still_run = !end_child(run);
            return end;
        }
    }
}

static spisor_quiet_end run_child(posix_run *run) {
    int error = open_kept(run, &run->kept[0], run->asked->output);
    error = error != 0 ? error : open_kept(run, &run->kept[1], run->asked->errors);
    error = error != 0 ? error : spawn_child(run);
    close_end(&run->kept[0].write_end);
    close_end(&run->kept[1].write_end);
    error = error != 0 ? error : hold_group(run);
    if (error != 0) {
        spisor_quiet_outcome outcome = error == ENOMEM      ? SPISOR_QUIET_OUT_OF_MEMORY
                                       : run->has_no_file ? SPISOR_QUIET_NO_FILE
                                                          : SPISOR_QUIET_NOT_STARTED;
        spisor_quiet_end end = {outcome, 0, (unsigned long)error, run->may_still_run};
        return end;
    }
    spisor_quiet_end end = await_end(run);
    if (end.outcome == SPISOR_QUIET_LEFT || (end.outcome == SPISOR_QUIET_ENDED && run->asked->leaves_rest)) {
        spisor_group_watcher_let_go(&run->watcher);
    } else if (!spisor_group_watcher_release(&run->watcher, ending_until(run))) {
        end.may_still_run = 1;
    }
    return end;
}

spisor_quiet_end spisor_run_quietly(const spisor_quiet_run *asked) {
    posix_run run = {.asked = asked,
                     .kept = {{-1, -1, NULL, 0}, {-1, -1, NULL, 0}},
                     .stop = asked->stop,
                     .is_grouped = asked->is_grouped || asked->stop != NULL,
                     .watcher = {0, -1, 0}};
    spisor_quiet_end end = run_child(&run);
    close_end(&run.kept[0].read_end);
    close_end(&run.kept[1].read_end);
    int is_output_ended = spisor_quiet_text_end(asked->output);
    int is_errors_ended = spisor_quiet_text_end(asked->errors);
    if (!is_output_ended || !is_errors_ended) {
        end.outcome = SPISOR_QUIET_OUT_OF_MEMORY;
    }
    return end;
}

void spisor_quiet_reason(const spisor_quiet_end *end, char reason[SPISOR_QUIET_REASON_BYTES]) {
    const char *said = end->outcome == SPISOR_QUIET_TIMED_OUT ? "it did not exit in time and was stopped"
                       : end->outcome == SPISOR_QUIET_STOPPED ? "it was stopped"
                       : end->outcome == SPISOR_QUIET_LEFT    ? SPISOR_QUIET_GOES_ON
                       : end->outcome == SPISOR_QUIET_LOST    ? "the system did not say how it ended"
                       : end->outcome == SPISOR_QUIET_WROTE_TOO_MUCH ? SPISOR_QUIET_TOO_MUCH
                                                                     : strerror((int)end->error);
    snprintf(reason, SPISOR_QUIET_REASON_BYTES, "%s%s", said, end->may_still_run ? SPISOR_QUIET_MAY_STILL_RUN : "");
}
