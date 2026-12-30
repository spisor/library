#ifndef SPISOR_QUIET_PROCESS_H
#define SPISOR_QUIET_PROCESS_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "process_stop.h"
#include "quiet_text.h"

#if defined(_WIN32)
#include <wchar.h>
#endif

/** Far more than what a program says beside an answer, and little for a disk. */
#define SPISOR_QUIET_MOST_UNKEPT_BYTES ((uint64_t)64 * 1024 * 1024)

/** An open file as the system names it: a HANDLE on Windows, a descriptor elsewhere. */
#if defined(_WIN32)
typedef void *spisor_stream;
#else
typedef int spisor_stream;
#endif

/**
 * One run of the absolute `executable` with `arguments`, an array of strings or NULL, that shows nothing: no window, and
 * each standard stream on the null device unless a member says otherwise.
 *
 * `environment`, an object of strings, replaces this process's, and `directory` the folder it runs in, each NULL for this
 * process's own. Its standard input is `input`, NULL for none, or the file at `input_path`; its standard output is kept
 * in `output` or written to the file at `output_path`, created or emptied first, and its standard error kept in `errors`.
 * After `most_milliseconds` it is stopped, 0 for however long it takes, and as soon as `is_given_up`, NULL for never and
 * asked with `given_up_by` again and again while it runs, says so. `stop`, NULL for none, stops it from any thread.
 *
 * With `is_grouped`, or a stop, a stop reaches every process the child started, and so does the end of this process, a
 * hard kill included. What is left of them when the child ends by itself is ended too, or with `leaves_rest` let go.
 * The run answers once all it ends have ended, the child too. Where that is not known five seconds after it began to end
 * them, as when the system holds one in a call nothing ends, it answers with `may_still_run` 1, the outcome the same.
 * As soon as `is_left`, NULL for never and asked with `left_by` as `is_given_up` is, says so, the run answers at once and
 * the child goes on with all it started, also after this process: nothing stops it. What such a run keeps goes through
 * files without a name, so what is written after that is taken by the disk and read by nobody. While it is waited for it
 * is stopped once one of them holds SPISOR_QUIET_MOST_UNKEPT_BYTES more than is kept of it; once left, nothing limits them.
 * On Windows `line`, when not NULL, is the whole command line, which names the program in place of the other two.
 *
 * @implNote Both files are opened here, through the wide APIs on Windows, so a path the child could not take as an
 * argument never reaches its command line: System32's bsdtar reads its arguments in the ANSI codepage, so a letter
 * outside it, or a path deeper than MAX_PATH, is refused there.
 */
typedef struct spisor_quiet_run {
    const char *executable;
    const cJSON *arguments;
    const cJSON *environment;
    const char *directory;
    const spisor_stream *input;
    const char *input_path;
    const char *output_path;
    spisor_quiet_text *output;
    spisor_quiet_text *errors;
    unsigned most_milliseconds;
    int (*is_given_up)(void *given_up_by);
    void *given_up_by;
    int (*is_left)(void *left_by);
    void *left_by;
    spisor_process_stop *stop;
    int is_grouped;
    int leaves_rest;
#if defined(_WIN32)
    wchar_t *line;
#endif
} spisor_quiet_run;

typedef enum spisor_quiet_outcome {
    /** The child ended by itself, `exit_code` its own, 128 plus the signal's number for one a signal ended. */
    SPISOR_QUIET_ENDED,
    /** The stop ended the child, `exit_code` then the stop's. */
    SPISOR_QUIET_STOPPED,
    /** Its time was up, or it was given up. */
    SPISOR_QUIET_TIMED_OUT,
    /** It was stopped for what it wrote to a file. */
    SPISOR_QUIET_WROTE_TOO_MUCH,
    /** The child was left, and goes on. */
    SPISOR_QUIET_LEFT,
    /** The child ran, and the system would not say how it ended. */
    SPISOR_QUIET_LOST,
    /** Nothing ran, `error` the system's reason. */
    SPISOR_QUIET_NOT_STARTED,
    /** Nothing ran, since the temporary folder took no file for what it writes, `error` the system's reason. */
    SPISOR_QUIET_NO_FILE,
    SPISOR_QUIET_OUT_OF_MEMORY
} spisor_quiet_outcome;

typedef struct spisor_quiet_end {
    spisor_quiet_outcome outcome;
    int64_t exit_code;
    unsigned long error;
    int may_still_run;
} spisor_quiet_end;

/**
 * Runs run and waits for its end. The kept streams are ended texts unless memory ran out, whatever the outcome, and are
 * the caller's to free.
 *
 * @implNote On Windows the child gets only its three standard streams; elsewhere it also gets each file of the caller's
 * that does not close on exec.
 * What it writes is read while it runs, so a child writing more than a pipe holds never blocks, and for a moment after
 * it ended, so a grandchild that holds the pipe, as a node shim's node does, never holds the run open. A run that may be
 * left has files in place of pipes, since a write to a pipe nobody reads ends most programs; it answers as the child ends,
 * without that moment, so what a grandchild says later is not in the answer. A job on Windows and a process group
 * elsewhere hold what is grouped, the job killed on close and its one handle never inherited, the
 * group killed by a watcher in it (group_watcher.h) once its pipe from this process ends. On every OS a descendant that
 * asks to leave is let go: CREATE_BREAKAWAY_FROM_JOB on Windows, which the job allows, setsid or setpgid elsewhere, so a
 * host an action starts to outlive it does. The stop is taken back as soon as the child is seen to end, so a request
 * after that stops nothing. A grouped child elsewhere is in the background of the terminal, so one that opens the
 * terminal itself to read from it is held by the system until its time is up.
 */
spisor_quiet_end spisor_run_quietly(const spisor_quiet_run *run);

/** What a reason says of a run that wrote too much. */
#define SPISOR_QUIET_TOO_MUCH "it wrote more than anybody reads and was stopped"
/** What a reason says of a run that was left. */
#define SPISOR_QUIET_GOES_ON "nobody waited for it any longer, and it goes on by itself"
/** What a reason says behind the rest of a run with `may_still_run`. */
#define SPISOR_QUIET_MAY_STILL_RUN ", though something it started may still run"

/** Room for what spisor_quiet_reason writes. */
#define SPISOR_QUIET_REASON_BYTES 256

/** Why a run gave no exit code of its own, and that something may still run, for a sentence that names the program. */
void spisor_quiet_reason(const spisor_quiet_end *end, char reason[SPISOR_QUIET_REASON_BYTES]);

#endif
