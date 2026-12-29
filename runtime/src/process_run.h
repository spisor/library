#ifndef RUNTIME_PROCESS_RUN_H
#define RUNTIME_PROCESS_RUN_H

#include <stdint.h>

#include "cJSON.h"
#include "download/cancel.h"
#include "runtime/processes.h"
#include "secret_pipe.h"

/** At most this much of a run's standard output or error is kept; the rest is read and dropped. */
#define RUNTIME_RUN_OUTPUT_LIMIT 4096

/**
 * Runs the absolute executable with arguments, an array of strings or NULL, under the caller's
 * environment with its standard input and error on the null device, and waits for it to exit: 1 with
 * *exit_code set, 0 with *problem set (freed) when it could not be started, or did not exit
 * within timeout_milliseconds or before stop, NULL for none, was stopped, and was terminated, and 0 with
 * *problem NULL when memory ran out. With output not NULL its standard output, up to
 * RUNTIME_RUN_OUTPUT_LIMIT bytes, is answered there (freed); without, it goes to the null device too.
 */
int runtime_run_to_exit(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, download_cancel *stop,
                        int *exit_code, char **output, char **problem);

/**
 * runtime_run_to_exit with the file input as the run's standard input and its standard output written
 * to the file output, created or emptied first; no output is answered.
 */
int runtime_run_between_files(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                              download_cancel *stop, const char *input, const char *output, int *exit_code, char **problem);

/**
 * One run whose standard error is taken: the absolute `executable` with `arguments`, an array of strings, under
 * `environment`, an object of strings that replaces the caller's, `cancel`, NULL for none, which stops the child
 * and every process it started, `secrets`, the filled pipe it reads as its standard input, NULL for none, and
 * `most_milliseconds` after which it is stopped and counts as not run, 0 for however long it takes.
 */
typedef struct runtime_reported_run {
    const char *executable;
    const cJSON *arguments;
    const cJSON *environment;
    runtime_processes_cancel *cancel;
    const runtime_secret_pipe *secrets;
    unsigned most_milliseconds;
} runtime_reported_run;

/**
 * Runs the run's executable, its standard output on the null device and its standard input too without `secrets`, and
 * waits for it to exit, unless its cancel is requested or its time is up: 1 with *exit_code set, never negative, a
 * Windows code kept unsigned, in *errors (freed) the last RUNTIME_RUN_OUTPUT_LIMIT bytes of its standard error as
 * spisor_utf8_text makes them text, and *cancelled 1 when the cancel stopped it, its exit code then the stop's; 0
 * with *problem set (freed) when environment holds a value that is no string, which starts nothing, or the run could
 * not be started, and with *problem NULL when memory ran out. *may_still_run is 1 when what the run ended may run on, as
 * spisor_quiet_end says it, which *problem then says too. The cancel is attached once the child runs, and taken back
 * before the run lets go of the child.
 *
 * @implNote How a run is held, stopped and let go is spisor_run_quietly's (quiet_process.h). With a cancel what is left of
 * the run's processes when it ends is ended too. The end of the standard error is kept rather than its start since a
 * run reports what failed last, after whatever warnings came first.
 */
int runtime_run_reporting_errors(const runtime_reported_run *reported, int64_t *exit_code, char **errors, int *cancelled,
                                 int *may_still_run, char **problem);

#endif
