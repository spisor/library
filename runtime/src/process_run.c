#include "process_run.h"

#include <string.h>

#include "action_cancel.h"
#include "allocation.h"
#include "quiet_process.h"
#include "stopping.h"
#include "text_builder.h"
#include "utf8_text.h"

#define NOT_TEXT_ENVIRONMENT "its environment holds a variable whose value is no text"

static char *problem_of(const char *executable, const char *reason) {
    const char *parts[4] = {"could not run ", executable, ": ", reason};
    return spisor_joined_text(parts, 4);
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

/** Whether the run ended with an exit code; 0 with *problem set, or NULL when memory ran out. */
static int has_ended(const char *executable, const spisor_quiet_end *end, char **problem) {
    char reason[SPISOR_QUIET_REASON_BYTES];
    *problem = NULL;
    if (end->outcome == SPISOR_QUIET_ENDED || end->outcome == SPISOR_QUIET_STOPPED) {
        return 1;
    }
    if (end->outcome != SPISOR_QUIET_OUT_OF_MEMORY) {
        spisor_quiet_reason(end, reason);
        *problem = problem_of(executable, reason);
    }
    return 0;
}

static int is_stopped(void *stop) {
    return runtime_is_stopped(stop);
}

int runtime_run_to_exit(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, download_cancel *stop,
                        int *exit_code, char **output, char **problem) {
    spisor_quiet_text kept = {.most_bytes = RUNTIME_RUN_OUTPUT_LIMIT};
    spisor_quiet_run run = {.executable = executable,
                            .arguments = arguments,
                            .output = output == NULL ? NULL : &kept,
                            .most_milliseconds = timeout_milliseconds,
                            .is_given_up = is_stopped,
                            .given_up_by = stop};
    spisor_quiet_end end = spisor_run_quietly(&run);
    if (!has_ended(executable, &end, problem)) {
        spisor_memory_release(kept.bytes);
        return 0;
    }
    *exit_code = (int)end.exit_code;
    if (output != NULL) {
        *output = kept.bytes;
    }
    return 1;
}

int runtime_run_between_files(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                              download_cancel *stop, const char *input, const char *output, int *exit_code, char **problem) {
    spisor_quiet_run run = {.executable = executable,
                            .arguments = arguments,
                            .input_path = input,
                            .output_path = output,
                            .most_milliseconds = timeout_milliseconds,
                            .is_given_up = is_stopped,
                            .given_up_by = stop};
    spisor_quiet_end end = spisor_run_quietly(&run);
    if (!has_ended(executable, &end, problem)) {
        return 0;
    }
    *exit_code = (int)end.exit_code;
    return 1;
}

int runtime_run_reporting_errors(const runtime_reported_run *reported, int64_t *exit_code, char **errors, int *cancelled,
                                 int *may_still_run, char **problem) {
    spisor_quiet_text kept = {.most_bytes = RUNTIME_RUN_OUTPUT_LIMIT, .keeps_last = 1};
    spisor_quiet_run run = {.executable = reported->executable,
                            .arguments = reported->arguments,
                            .environment = reported->environment,
                            .input = reported->secrets == NULL ? NULL : &reported->secrets->read_end,
                            .errors = &kept,
                            .most_milliseconds = reported->most_milliseconds,
                            .stop = reported->cancel == NULL ? NULL : &reported->cancel->stop};
    *cancelled = 0;
    *may_still_run = 0;
    if (!is_text_environment(reported->environment)) {
        *problem = problem_of(reported->executable, NOT_TEXT_ENVIRONMENT);
        return 0;
    }
    spisor_quiet_end end = spisor_run_quietly(&run);
    int ran = has_ended(reported->executable, &end, problem);
    *may_still_run = end.may_still_run;
    if (ran) {
        *exit_code = end.exit_code;
        *cancelled = end.outcome == SPISOR_QUIET_STOPPED;
        *errors = spisor_utf8_text(kept.bytes, kept.length, kept.is_cut);
        ran = *errors != NULL;
    }
    spisor_memory_release(kept.bytes);
    return ran;
}
