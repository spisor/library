#ifndef CLI_CHILD_H
#define CLI_CHILD_H

#include "cJSON.h"

/** An open file as the system names it: a HANDLE on Windows, a descriptor elsewhere. */
#if defined(_WIN32)
typedef void *cli_stream;
#else
typedef int cli_stream;
#endif

/** Told the pid of the child once it runs. */
typedef void (*cli_child_started)(double pid, void *context);

/** What a run tells its caller: started with the pid once the child runs, and tick every interval while it does. */
typedef struct cli_child_watch {
    cli_child_started started;
    void (*tick)(void *context);
    unsigned interval_milliseconds;
    void *context;
} cli_child_watch;

/**
 * Runs executable with arguments, an array of strings, as this process's child sharing its terminal and
 * standard streams, under environment (this process's own when NULL), and answers 1 with its exit code in
 * *exit_code: 128 plus the signal's number when a signal ended it. watch, when not NULL, is told the pid and
 * ticked while the child runs. The child reads *input as its standard input, this process's own when input is NULL. 0
 * with *refusal set when it could not be started, or with none when memory ran out.
 *
 * @implNote While the child runs this process outlives every stop the terminal sends: SIGINT, SIGQUIT and SIGHUP
 * reach the child from the terminal itself, so only a SIGTERM, which is sent to this process alone, is
 * passed on. One this process was started to ignore, as under nohup, the child ignores too. On Windows the console
 * delivers Ctrl+C to the child too. There a .cmd or .bat file runs through
 * the command shell, which Windows needs to start one and which takes 8,191 characters, so a longer command is refused,
 * as is an argument cli_batch_hazard finds something in.
 *
 * On POSIX a child that stops, as with Ctrl+Z, has this process's whole group stop with it, every thread of the caller
 * included, until the shell has them go on. Any other thread of the caller holds SIGCONT back meanwhile, or a stop may
 * have to be continued twice.
 *
 * After a child that was killed and left the terminal set otherwise, the terminal is put back as it was before the child,
 * out of the second screen, so a caller that draws there itself draws anew. Windows does not say that a program was
 * killed, since who ends one chooses its code, so there any code but 0 counts.
 */
int cli_run_child(const char *executable, const cJSON *arguments, const cJSON *environment,
                   const cli_stream *input, const cli_child_watch *watch, int *exit_code, cJSON **refusal);

/**
 * Runs executable with arguments in this process's place under this process's environment and never
 * returns, but with the refusal when it cannot start: execv on POSIX, so the pid stays and watch is never
 * called; on Windows, where a process cannot be replaced, as cli_run_child with watch, exiting with its code,
 * except that a process with no console at all starts it with a console that has no window.
 */
cJSON *cli_replace_process(const char *executable, const cJSON *arguments, const cli_child_watch *watch);

#if defined(_WIN32)
/**
 * Has Windows show no dialog for what this process or a background one it starts cannot load or run, which nobody may be
 * there to close; the application is started with the error mode this process was given.
 */
void cli_take_errors_silently(void);
#endif

#endif
