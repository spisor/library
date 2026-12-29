#include "cli/quiet_run.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "cli/npm_shim.h"
#include "cli/refusal.h"
#include "followed_entry.h"
#include "nameless_file.h"
#include "quiet_process.h"
#include "spisor/mutex.h"
#include "utf8_text.h"

#if defined(_WIN32)
#include <windows.h>

#include "cli/windows_command.h"
#include "cli/windows_line.h"
#endif

#define TIMEOUT_FIX "ask again, or run it in a terminal of its own to see what it waits for"
#define TOO_MUCH_FIX "run it in a terminal of its own to see what it writes"
#define FOLDER_FIX "make sure that folder is there, has room and is yours to write to, or name another with "
#define LONGEST_CHARACTER 4

struct cli_quiet_stop {
    spisor_process_stop stop;
    spisor_mutex lock;
    int is_left;
};

cli_quiet_stop *cli_open_quiet_stop(void) {
    static const spisor_mutex UNHELD = SPISOR_MUTEX_INIT;
    cli_quiet_stop *stop = spisor_memory_allocate(sizeof *stop);
    if (stop != NULL) {
        stop->lock = UNHELD;
        stop->is_left = 0;
        spisor_process_stop_prepare(&stop->stop);
    }
    return stop;
}

void cli_request_quiet_stop(cli_quiet_stop *stop) {
    spisor_process_stop_request(&stop->stop);
}

void cli_leave_quiet_run(cli_quiet_stop *stop) {
    spisor_mutex_lock(&stop->lock);
    stop->is_left = 1;
    spisor_mutex_unlock(&stop->lock);
}

static int is_left(void *context) {
    cli_quiet_stop *stop = context;
    spisor_mutex_lock(&stop->lock);
    int is_left = stop->is_left;
    spisor_mutex_unlock(&stop->lock);
    return is_left;
}

void cli_free_quiet_stop(cli_quiet_stop *stop) {
    spisor_memory_release(stop);
}

void cli_free_quiet_answer(cli_quiet_answer *answer) {
    spisor_memory_release(answer->output);
    spisor_memory_release(answer->errors);
    memset(answer, 0, sizeof *answer);
}

/** How many of length bytes stand before a character that was cut off at their end. */
static size_t whole_characters(const char *bytes, size_t length) {
    size_t start = length;
    while (start > 0 && length - start < LONGEST_CHARACTER - 1 && ((unsigned char)bytes[start - 1] & 0xC0) == 0x80) {
        start--;
    }
    unsigned char lead = start == 0 ? 0 : (unsigned char)bytes[start - 1];
    size_t needed = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return length - start + 1 < needed ? start - 1 : length;
}

static int fill_answer(cli_quiet_answer *answer, const spisor_quiet_end *end, const spisor_quiet_text *output,
                       const spisor_quiet_text *errors) {
    size_t length = output->is_cut ? whole_characters(output->bytes, output->length) : output->length;
    answer->exit_code = (int)end->exit_code;
    answer->output = spisor_utf8_text(output->bytes, length, 0);
    answer->is_output_cut = output->is_cut;
    answer->errors = spisor_utf8_text(errors->bytes, errors->length, errors->is_cut);
    answer->is_errors_cut = errors->is_cut;
    if (answer->output == NULL || answer->errors == NULL) {
        cli_free_quiet_answer(answer);
        return 0;
    }
    return 1;
}

static cJSON *timeout_refusal(const cli_quiet_run *run, const spisor_quiet_end *end) {
    char limit[64];
    snprintf(limit, sizeof limit, " took longer than %u ms and was stopped", run->timeout_milliseconds);
    const char *parts[3] = {run->executable, limit, end->may_still_run ? SPISOR_QUIET_MAY_STILL_RUN : ""};
    return cli_refusal(parts, 3, TIMEOUT_FIX);
}

/** The refusal of a program that did not start: of the folder it was to run in when that is none. */
static cJSON *unstarted_refusal(const cli_quiet_run *run, const spisor_quiet_end *end) {
    char reason[SPISOR_QUIET_REASON_BYTES];
    int out_of_memory = 0;
    if (run->directory != NULL && !spisor_is_followed_directory(run->directory, &out_of_memory)) {
        const char *parts[3] = {run->executable, " could not be started: there is no folder ", run->directory};
        return out_of_memory ? NULL : cli_refusal(parts, 3, "name a folder that is there");
    }
    spisor_quiet_reason(end, reason);
    return cli_start_refusal(run->executable, reason);
}

static cJSON *folder_refusal(const cli_quiet_run *run, const spisor_quiet_end *end) {
    char reason[SPISOR_QUIET_REASON_BYTES];
    char *folder = spisor_nameless_file_folder();
    spisor_quiet_reason(end, reason);
    const char *parts[] = {run->executable, " was not started: the temporary folder takes no file for what it says, ",
                           folder, ": ", reason};
    cJSON *refusal = folder == NULL ? NULL : cli_refusal(parts, 5, FOLDER_FIX SPISOR_NAMELESS_FILE_VARIABLE);
    spisor_memory_release(folder);
    return refusal;
}

/** Whether the program had started and did not end by itself, so what it was to do may be done in part. */
static int was_cut_short(const spisor_quiet_end *end) {
    return end->outcome != SPISOR_QUIET_ENDED && end->outcome != SPISOR_QUIET_NOT_STARTED &&
           end->outcome != SPISOR_QUIET_NO_FILE && end->outcome != SPISOR_QUIET_OUT_OF_MEMORY;
}

/** Why the run gave no answer; NULL when memory ran out. */
static cJSON *refusal_of(const cli_quiet_run *run, const spisor_quiet_end *end) {
    char reason[SPISOR_QUIET_REASON_BYTES];
    const char *parts[3] = {run->executable, " gave no answer: ", reason};
    switch (end->outcome) {
        case SPISOR_QUIET_NOT_STARTED:
            return unstarted_refusal(run, end);
        case SPISOR_QUIET_NO_FILE:
            return folder_refusal(run, end);
        case SPISOR_QUIET_WROTE_TOO_MUCH:
            spisor_quiet_reason(end, reason);
            return cli_refusal(parts, 3, TOO_MUCH_FIX);
        case SPISOR_QUIET_TIMED_OUT:
            return timeout_refusal(run, end);
        case SPISOR_QUIET_STOPPED:
        case SPISOR_QUIET_LEFT:
        case SPISOR_QUIET_LOST:
            spisor_quiet_reason(end, reason);
            return cli_refusal(parts, 3, "ask again");
        default:
            return NULL;
    }
}

static int run_and_answer(const cli_quiet_run *run, spisor_quiet_run *quiet, cli_quiet_answer *answer, cJSON **refusal) {
    spisor_quiet_text output = {.most_bytes = run->most_bytes};
    spisor_quiet_text errors = {.most_bytes = CLI_QUIET_ERRORS_BYTES, .keeps_last = 1};
    quiet->output = &output;
    quiet->errors = &errors;
    spisor_quiet_end end = spisor_run_quietly(quiet);
    int answered = end.outcome == SPISOR_QUIET_ENDED && fill_answer(answer, &end, &output, &errors);
    if (!answered && end.outcome != SPISOR_QUIET_ENDED) {
        *refusal = refusal_of(run, &end);
        answer->is_cut_short = was_cut_short(&end);
    }
    spisor_memory_release(output.bytes);
    spisor_memory_release(errors.bytes);
    return answered;
}

static int run_program(const cli_quiet_run *run, const char *executable, const cJSON *arguments,
                       cli_quiet_answer *answer, cJSON **refusal) {
    spisor_quiet_run quiet = {.executable = executable,
                              .arguments = arguments,
                              .environment = run->environment,
                              .directory = run->directory,
                              .most_milliseconds = run->timeout_milliseconds,
                              .is_left = run->stop == NULL || !run->may_be_left ? NULL : is_left,
                              .left_by = run->stop,
                              .stop = run->stop == NULL ? NULL : &run->stop->stop,
                              .is_grouped = 1,
                              .leaves_rest = 1};
#if defined(_WIN32)
    if (cli_needs_command_shell(executable)) {
        quiet.line = cli_windows_line(executable, arguments, run->environment, refusal);
        int answered = quiet.line != NULL && run_and_answer(run, &quiet, answer, refusal);
        spisor_memory_release(quiet.line);
        return answered;
    }
#endif
    return run_and_answer(run, &quiet, answer, refusal);
}

/** The start of the program behind an npm shim, NULL when executable is none, or with *out_of_memory set. */
static cJSON *shim_start(const cli_quiet_run *run, int *out_of_memory) {
#if defined(_WIN32)
    if (cli_needs_command_shell(run->executable)) {
        return cli_npm_shim_start(run->executable, run->arguments, run->environment, out_of_memory);
    }
#endif
    (void)run;
    (void)out_of_memory;
    return NULL;
}

static int run_resolved(const cli_quiet_run *run, cli_quiet_answer *answer, cJSON **refusal) {
    int out_of_memory = 0;
#if defined(_WIN32)
    if (!cli_are_encoded(run->arguments)) {
        *refusal = cli_unencoded_refusal(run->executable);
        return 0;
    }
#endif
    cJSON *start = shim_start(run, &out_of_memory);
    if (out_of_memory) {
        return 0;
    }
    if (start == NULL) {
        return run_program(run, run->executable, run->arguments, answer, refusal);
    }
    int answered = run_program(run, cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(start, "executable")),
                               cJSON_GetObjectItemCaseSensitive(start, "arguments"), answer, refusal);
    cJSON_Delete(start);
    return answered;
}

int cli_run_quietly(const cli_quiet_run *run, cli_quiet_answer *answer, cJSON **refusal) {
    memset(answer, 0, sizeof *answer);
    *refusal = NULL;
    if (run->stop == NULL) {
        return run_resolved(run, answer, refusal);
    }
    if (!spisor_process_stop_enter(&run->stop->stop)) {
        const char *parts[2] = {run->executable, " was not started: its stop is held by another run"};
        *refusal = cli_refusal(parts, 2, "give each run a stop of its own");
        return 0;
    }
    int answered = run_resolved(run, answer, refusal);
    spisor_process_stop_leave(&run->stop->stop);
    return answered;
}
