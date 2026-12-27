#ifndef RUNTIME_HOST_RUN_H
#define RUNTIME_HOST_RUN_H

#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "catalog_time.h"
#include "download/cancel.h"
#include "spisor/status.h"
#include "thread.h"

/** The exit code of a run that failed: a plugin not activated, an action that threw or never ran, or a failed call. */
#define RUNTIME_HOST_EXIT_FAILED 1u

/** How far a run has come: planned by its start, running once its started answered OK, then ended. */
typedef enum runtime_host_phase { RUNTIME_HOST_PLANNED, RUNTIME_HOST_RUNNING, RUNTIME_HOST_ENDED } runtime_host_phase;

/**
 * A SERVE run's timers: when its next turn (the run record's stamp and, unless it runs in-process, the holders'
 * prune), its next update check and, when it crosses into other layers, its next look at them are due, each due before
 * its first tick, and how many turns in a row have failed.
 */
typedef struct runtime_host_timers {
    uint32_t ticked;
    int64_t next_turn;
    int64_t next_check;
    int64_t next_watch;
    uint32_t failed_turns;
} runtime_host_timers;

/**
 * An update check made beside a run's ticks, on a thread of its own: whether one was started and not yet joined, when it
 * was due, as `now` and as the text `at`, under the lock whether it `finished`, and how, and what `stop` ends it by, for the
 * run not to outlast its own end by it.
 *
 * @implNote A check waits on the network and reads every installed file, and a tick that waited for it would leave the
 * run blind to a layer it lost, in the way of the one that takes its place, and without a word that it lives, for which
 * the loader's windows end it.
 */
typedef struct runtime_update_check {
    runtime_thread thread;
    int started;
    int64_t now;
    char at[RUNTIME_CATALOG_TIME_SIZE];
    spisor_mutex lock;
    int finished;
    download_cancel *stop;
    spisor_status status;
} runtime_update_check;

/**
 * The time a run has to leave (host_run_leaving.h): whether a thread `is_running` that watches for it, with one more
 * that `clears` up after the run when it did not; and under the lock whether the time `has_begun`; when the log's
 * session began, `log_start`, empty for none; whether it `is_over`, the run having left, or `is_up`, and whether then
 * all `is_cleared`.
 */
typedef struct runtime_leaving_time {
    runtime_thread thread;
    runtime_thread clears;
    int is_running;
    char log_start[RUNTIME_CATALOG_TIME_SIZE];
    spisor_mutex lock;
    runtime_condition changed;
    int has_begun;
    int is_over;
    int is_up;
    int is_cleared;
} runtime_leaving_time;

/**
 * One run of a loader's plugins as `weivel.host`'s start decided it, held until its stop: the `mode`, a
 * weivel_standard_host_mode; the loader's `host_id`; `started`, what hosts.start answered, whose plan names the run
 * record; `located`, cache.locate's answer over that plan's plugins, its problems the versions it could not run;
 * `libraries`, the plan's libraries as [{binary, declaration}]; for an ACTION run `action`, {plugin, name, service,
 * method, arguments}, the plugin's manifest path, the action's id, the service and method its declared call names and
 * the arguments ui.action merged, else NULL; its `phase`, a runtime_host_phase; the `exit_code` its stop answers, 0 for
 * a SERVE run and RUNTIME_HOST_EXIT_FAILED for an ACTION run until its action answered; its `timers`; and `in_process`,
 * 1 for a SERVE run that serves the process it runs in alone, as a host started inside another application's process
 * does, which never reads or writes the loader's holders and ready records, so any number of such runs serve at once,
 * each in its own process; `anchored`, 1 for a SERVE run that stands for such a run in the loader's session: it starts
 * no plugin and connects to no layer, though it waits for each and is replaced as a front door is; and `run_id`, the
 * identity hosts.start answered, under which the run publishes its ready record and prunes its holders; and for an
 * ACTION run `result_path`, the file its action's result is written to, NULL for none; and for a run that crosses into
 * other layers `uncrossed`, 1 when its program is too old to carry the crossings, all of which it can do without; and
 * `update_check`, the check beside its ticks; and `notice`, what its start tells the user, NULL for nothing; and
 * `unstarted`, why the plugin of an ACTION run did not start, NULL for one that did; and `leaving`, the time it has
 * once it ended.
 */
typedef struct runtime_host_run {
    uint32_t mode;
    char *host_id;
    cJSON *started;
    cJSON *located;
    cJSON *libraries;
    cJSON *action;
    uint32_t phase;
    uint32_t exit_code;
    runtime_host_timers timers;
    int in_process;
    int anchored;
    char *run_id;
    char *result_path;
    int uncrossed;
    runtime_update_check update_check;
    char *notice;
    char *unstarted;
    runtime_leaving_time leaving;
} runtime_host_run;

/**
 * Starts the run `arguments` name in `environment`, an object of variable names to values, each form led by the
 * layer's language, as a catalog names a plugin's: `<language> <loader id>` serves, `<language> <loader id>
 * in-process` serves in-process, `<language> <loader id> anchor` stands in the session for a front door that serves
 * in-process, `<language> <loader id> action <plugin> <action> <input> [<result>]` runs one action,
 * the input a JSON object and the result, when given, a path runtime_is_result_path accepts in the state place. The
 * layer is the language-host item `<language>-host` at the version its boot hint names,
 * beside every library the hint names; hosts.start plans the layer's run,
 * a SERVE run as the loader's session start; the plan's libraries are the hinted ones with a binary but runtime
 * itself, which the program was started with, and its plugins are those cache.locate finds of the plan's. An ACTION
 * run's plugin must be one of them, and ui.action merges the action's arguments from its manifest. The scopes begin
 * last, over the loader's home and the places. The secrets an action declares are read from this process's standard
 * input, as runtime_open_secret_pipe fills it, and never from `arguments`.
 *
 * @return the run, freed with runtime_host_run_end; NULL with `*refusal` set to {message, fix} for arguments that name
 * no run, a result path outside the results folder, a layer with no hinted version, a refused hosts.start, a located
 * plugin with no entry, a plugin the plan does not run, a manifest that cannot be read, an action ui.action refuses, or scopes that cannot begin, or with it NULL
 * when memory runs out. A run that is not answered leaves no run record of its own and no scopes begun, and a refused
 * SERVE run that is not in-process publishes its refusal to the ready record of the identity its layer runs as once
 * its places resolved, the loader's when that identity cannot be read.
 */
runtime_host_run *runtime_host_run_start(const char *const *arguments, size_t argument_count,
                                         const cJSON *environment, cJSON **refusal);

/** Ends the scopes, removes the run record the run's plan wrote and frees the run. NULL does nothing. */
void runtime_host_run_end(runtime_host_run *run);

#endif
