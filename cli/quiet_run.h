#ifndef CLI_QUIET_RUN_H
#define CLI_QUIET_RUN_H

#include <stddef.h>

#include "cJSON.h"

/** @file A program that is asked something while this one goes on, and shows nothing itself. */

/** How much of a quiet run's standard error is kept, its end. */
#define CLI_QUIET_ERRORS_BYTES 4096

/** What stops one quiet run at a time from any thread, before or while it runs. Once requested it stays requested. */
typedef struct cli_quiet_stop cli_quiet_stop;

/** A stop that is not requested; NULL when memory runs out. */
cli_quiet_stop *cli_open_quiet_stop(void);

/** Stops the run it was given to, with every program that one started, before this returns. */
void cli_request_quiet_stop(cli_quiet_stop *stop);

/**
 * Has the run it was given to, one that `may_be_left`, answer at once that nobody waits for it, while the program goes on
 * with every one it started, also after this process: for one that may just be starting what others use.
 */
void cli_leave_quiet_run(cli_quiet_stop *stop);

/** Frees a stop no run holds; nothing for NULL. */
void cli_free_quiet_stop(cli_quiet_stop *stop);

/**
 * The program at the absolute path `executable` with `arguments`, an array of strings or NULL, under `environment`, an
 * object of strings, and in `directory`, each NULL for this process's own. It is stopped after `timeout_milliseconds`, 0
 * for never. At most `most_bytes` of its standard output are kept. `stop` may be NULL.
 *
 * One that `may_be_left`, by its `stop`, writes to files without a name in the system's temporary folder, so that it can
 * go on writing once nobody reads it. They are gone once no process holds them, and grow until then with all that is written: it is not
 * for a program that leaves a service which writes to the streams it was given. While it is waited for it is stopped once
 * it wrote 64 MiB more to one of them than is kept; one that was let go is limited by nobody but the disk. What something
 * it started says after it ended is not waited for, and a program that opens `/dev/stdout` or `/dev/stderr` anew and
 * empties it, as `>` in a shell does, wipes what was said before.
 */
typedef struct cli_quiet_run {
    const char *executable;
    const cJSON *arguments;
    const cJSON *environment;
    const char *directory;
    unsigned timeout_milliseconds;
    size_t most_bytes;
    cli_quiet_stop *stop;
    int may_be_left;
} cli_quiet_run;

/**
 * What a quiet run said: the start of its standard output and the end of its standard error, each whole characters of
 * UTF-8 with U+FFFD for what is none, and whether either was longer than what is kept. Of a run that gave no answer only
 * `is_cut_short` is told: whether the program had started, so that what it was to do may be done in part.
 */
typedef struct cli_quiet_answer {
    int exit_code;
    char *output;
    int is_output_cut;
    char *errors;
    int is_errors_cut;
    int is_cut_short;
} cli_quiet_answer;

/**
 * Runs run and waits for it: 1 with answer filled, whatever its exit code, 128 plus the signal's number when a signal
 * ended it. 0 with nothing to free and *refusal set when it could not be started, took too long, wrote too much, was
 * stopped or left, or with *refusal NULL when memory ran out. On Windows an argument that is no valid UTF-8 is refused and not repeated.
 *
 * It has no window, and its standard input is at its end from the start. The timeout and the stop end every program it
 * started too, and so does the end of this process. What it leaves behind when it ends by itself goes on, as a service
 * it started does.
 *
 * @implNote On Windows the batch file npm writes for a command is started as the program it names, any other through the
 * command shell, refused as cli_run_child refuses it. A program that leaves its process group, or its job on Windows, is
 * out of reach of the timeout and the stop.
 */
int cli_run_quietly(const cli_quiet_run *run, cli_quiet_answer *answer, cJSON **refusal);

/** Frees what answer holds. */
void cli_free_quiet_answer(cli_quiet_answer *answer);

#endif
