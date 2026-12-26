#ifndef RUNTIME_PROCESS_RUN_H
#define RUNTIME_PROCESS_RUN_H

#include <stdint.h>

#include "cJSON.h"
#include "runtime/processes.h"
#include "secret_pipe.h"

/** At most this much of a run's standard output or error is kept; the rest is read and dropped. */
#define RUNTIME_RUN_OUTPUT_LIMIT 4096

/**
 * Runs the absolute executable with arguments, an array of strings or NULL, under the caller's
 * environment with its standard input and error on the null device, and waits for it to exit: 1 with
 * *exit_code set, 0 with *problem set (freed) when it could not be started, or did not exit
 * within timeout_milliseconds and was terminated, and 0 with *problem NULL when memory ran out. With
 * output not NULL its standard output, up to
 * RUNTIME_RUN_OUTPUT_LIMIT bytes, is answered there (freed); without, it goes to the null
 * device too.
 *
 * @implNote The child inherits only its three standard handles on Windows (a handle list, as
 * process_start.c starts a host), so a run never carries another of the caller's handles away.
 */
int runtime_run_to_exit(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds, int *exit_code,
                        char **output, char **problem);

/**
 * runtime_run_to_exit with the file input as the run's standard input and its standard output written
 * to the file output, created or emptied first; no output is answered.
 *
 * @implNote Both files are opened here, through the wide APIs on Windows, so a path the child could not
 * take as an argument never reaches its command line: System32's bsdtar reads its arguments in the ANSI
 * codepage, so a letter outside it, or a path deeper than MAX_PATH, is refused there.
 */
int runtime_run_between_files(const char *executable, const cJSON *arguments, unsigned timeout_milliseconds,
                              const char *input, const char *output, int *exit_code, char **problem);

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
 * runtime_utf8_text makes them text, and *cancelled 1 when the cancel stopped it, its exit code then the stop's; 0
 * with *problem set (freed) when environment holds a value that is no string, which starts nothing, or the run could
 * not be started, and with *problem NULL when memory ran out. The cancel is attached once the child runs, and taken
 * back before the run lets go of the child.
 *
 * @implNote On Windows it starts with CREATE_NO_WINDOW, as every run here does, so a caller with no console opens
 * no console window for it. With a cancel the child runs in a job object of its
 * own on Windows and leads a process group of its own elsewhere, which the cancel stops whole, and whatever of it still
 * runs ends when the run ends or this process ends, a hard kill included: the job is killed on close and its one
 * handle is never inherited, and a watcher in the group (group_watcher.h) kills the group once its pipe from this
 * process ends. On every OS a descendant that asks to leave is let go and is out of the cancel's and the end's reach:
 * CREATE_BREAKAWAY_FROM_JOB on Windows, which the job allows, and setsid or setpgid elsewhere, so a host an action
 * starts to outlive it does. The cancel is taken back as
 * soon as the child is seen to exit, so a request during the output's grace stops nothing, and the run counts as
 * cancelled only when the stop ended the child. The end of the standard error is kept rather than its start since a
 * run reports what failed last, after whatever warnings came first.
 */
int runtime_run_reporting_errors(const runtime_reported_run *reported, int64_t *exit_code, char **errors, int *cancelled,
                                 char **problem);

#endif
