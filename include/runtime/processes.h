#ifndef RUNTIME_PUBLIC_PROCESSES_H
#define RUNTIME_PUBLIC_PROCESSES_H

/**
 * @file
 * runtime's `processes.2` service: the background hosts kept alive while a holder process lives, recorded under
 * state/processes/, the readiness a session host publishes there, and the run records under state/bundles/runs/ that
 * name what every live start runs, and the child that runs one declared action. A size-prefixed struct is read only up
 * to its `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for the call; what an answer or a refusal
 * points at is the provider's until the release for its kind. A state is an absolute directory, a host id a plain file
 * name, and a process id above zero.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/definition.h"
#include "runtime/item_version.h"
#include "runtime/environment.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Process `holder` holding the background host `host_id`, started when no process recorded for it runs as the
 * absolute `executable` with its arguments, in `directory`, NULL for the state. A NULL `environment` with a count of 0
 * inherits the caller's environment; any other replaces it, so variables given with a count of 0 start the host with
 * an empty one. First shape ends at `directory`.
 */
typedef struct runtime_processes_hold_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    int64_t holder;
    const char *executable;
    const char *const *arguments;
    size_t argument_count;
    const runtime_variable *environment;
    size_t environment_count;
    const char *directory;
} runtime_processes_hold_argument;

/**
 * The host's process, whether this call started it, 0 or 1, and for one it started whether it runs outside the
 * caller's Windows job, 0 only when that job forbade breaking away. First shape ends at `storage`.
 */
typedef struct runtime_processes_hold_answer {
    uint32_t size;
    int64_t pid;
    uint32_t started;
    uint32_t outside_job;
    void *storage;
} runtime_processes_hold_answer;

/** Process `holder` of the background host `host_id`. First shape ends at `holder`. */
typedef struct runtime_processes_holder_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    int64_t holder;
} runtime_processes_holder_argument;

/** The holders left. First shape ends at `storage`. */
typedef struct runtime_processes_release_answer {
    uint32_t size;
    const int64_t *holders;
    size_t holder_count;
    void *storage;
} runtime_processes_release_answer;

/**
 * One check of the background host running as process `self`, at `now` in milliseconds since the epoch, 0 for the
 * current time, by a host that checks every `check_milliseconds`, 0 for 5000. The stamp it writes and the
 * age of the holders lock are read at `now`; whether another process runs the host is told by how long the machine was
 * awake since that one's stamp, whatever `now` is. First shape ends at `check_milliseconds`.
 */
typedef struct runtime_processes_prune_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    int64_t self;
    double now;
    double check_milliseconds;
} runtime_processes_prune_argument;

/** Whether the host is to exit, 0 or 1. First shape ends at `storage`. */
typedef struct runtime_processes_prune_answer {
    uint32_t size;
    uint32_t exit;
    void *storage;
} runtime_processes_prune_answer;

/**
 * The session host `host_id`, running as `pid`, ready with the `address` its front door answers at and the whole
 * `authorization` that one accepts, NULL for a front door that asks for none, both NULL for a host without an address,
 * or, with `refused` and its `fix`, unable to serve, which excludes both. First shape ends at `fix`.
 */
typedef struct runtime_processes_ready_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    int64_t pid;
    const char *address;
    const char *authorization;
    const char *refused;
    const char *fix;
} runtime_processes_ready_argument;

/**
 * The readiness of `host_id` running as `pid` to wait for, at most `timeout_milliseconds`. First shape ends at
 * `timeout_milliseconds`.
 */
typedef struct runtime_processes_await_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    int64_t pid;
    int64_t timeout_milliseconds;
} runtime_processes_await_argument;

/** How the ready host published that its front door is reached, NULL as in the argument. First shape ends at `storage`. */
typedef struct runtime_processes_await_answer {
    uint32_t size;
    const char *address;
    const char *authorization;
    void *storage;
} runtime_processes_await_answer;

/**
 * What this process runs as a start of `host_id`, stamped by a timer every `check_milliseconds`, 0 for 5000; with
 * `record`, a path an earlier call answered, that record is stamped again instead, NULL to write a new one. First shape
 * ends at `record`.
 */
typedef struct runtime_processes_record_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    const runtime_item_version *run;
    size_t run_count;
    double check_milliseconds;
    const char *record;
} runtime_processes_record_argument;

/** The run record's path. First shape ends at `storage`. */
typedef struct runtime_processes_record_answer {
    uint32_t size;
    const char *record;
    void *storage;
} runtime_processes_record_answer;

/** The state whose live runs to read at `now`, 0 for the current time. First shape ends at `now`. */
typedef struct runtime_processes_live_argument {
    uint32_t size;
    const char *state;
    double now;
} runtime_processes_live_argument;

/** What one live start runs. An element of an array, so it has no size. */
typedef struct runtime_processes_run {
    const runtime_item_version *versions;
    size_t version_count;
} runtime_processes_run;

/** What every live start of any host runs, in host and file name order. First shape ends at `storage`. */
typedef struct runtime_processes_live_answer {
    uint32_t size;
    const runtime_processes_run *runs;
    size_t run_count;
    void *storage;
} runtime_processes_live_answer;

/** The run record `record` of `host_id` to delete, NULL for every one of them. First shape ends at `record`. */
typedef struct runtime_processes_remove_argument {
    uint32_t size;
    const char *state;
    const char *host_id;
    const char *record;
} runtime_processes_remove_argument;

/**
 * A cancel for a running action, opened by open_cancel and freed by release_cancel once no run_action given it is
 * running. Requested once, it stays requested.
 */
typedef struct runtime_processes_cancel runtime_processes_cancel;

/**
 * One declared action to run as a child process: `loader_id`'s `plugin` running `action` with `input`, a JSON object's
 * text, its secrets among them, which reach the child through a pipe alone, in the user's `environment`, NULL with a count of 0 for this process's own, which resolves to the places
 * `cache` and `state` and which the child gets as its own; and `cancel`, NULL for none, which request_cancel stops the
 * run with; and `approved_reach`, NULL for none, what action_reach answered for this very run once the user was shown it
 * and agreed. First shape ends at `input`.
 */
typedef struct runtime_processes_run_action_argument {
    uint32_t size;
    const char *cache;
    const char *state;
    const runtime_variable *environment;
    size_t environment_count;
    const char *loader_id;
    const char *plugin;
    const char *action;
    const char *input;
    runtime_processes_cancel *cancel;
    const char *approved_reach;
} runtime_processes_run_action_argument;

/**
 * What an action's run would change of what its plugin may reach: `reach`, the addresses or other targets it adds or
 * takes out, NULL when it changes none; and `adds`, 1 when it adds them, 0 when it takes them out. First shape ends at
 * `storage`.
 */
typedef struct runtime_processes_reach_answer {
    uint32_t size;
    const char *reach;
    uint32_t adds;
    void *storage;
} runtime_processes_reach_answer;

/**
 * How the action's run ended: its `exit_code`, never negative, a Windows code as the unsigned number Windows reports;
 * the `result` its action answered, NULL when the run wrote none; and `failure`, NULL exactly when the exit code is 0,
 * else the reason its plugin's action failed with, or without one the end of what the run wrote to its standard error,
 * at most its last 4096 bytes, starting where a character does, each byte that is no UTF-8 and each NUL as U+FFFD,
 * trimmed, or a sentence naming the exit code when it wrote nothing, on Windows also in hex for a code at or above
 * 0x80000000; and `cancelled`, 1 when the argument's cancel stopped the run, its exit code then the stop's,
 * ERROR_CANCELLED on Windows and 128 + SIGKILL elsewhere, its result NULL and its failure saying it was cancelled, else
 * 0. Where something given for the run alone, or before it failed, could not be taken back out of its plugin's settings,
 * so that the plugin may still reach it, or something the run started may still run after it was told to end, a sentence
 * says what stays, why, and what the user can do. It stands behind the
 * text the caller shows anyway: behind `failure` where the run has one, else behind `said` of `result`, behind the `say` of
 * a question, or behind a `result` that is a text. A `result` without such a text says "Done." before it, and one that is
 * no record is the `answer` of the record that says it. The run's exit code stays its own, and a refusal carries the
 * sentence in its detail. First shape ends at `storage`.
 */
typedef struct runtime_processes_run_action_answer {
    uint32_t size;
    int64_t exit_code;
    const spisor_value *result;
    const char *failure;
    void *storage;
    uint32_t cancelled;
} runtime_processes_run_action_answer;

/**
 * The processes service. Every operation answers MALFORMED for an argument short of its first shape, a state that is
 * not absolute, a host id that is not a plain file name, a required text that is NULL or empty, a process id that is
 * not above zero, a time that is negative or not finite, an array whose count has no elements or holds a NULL or empty
 * text or an id twice, or an environment as runtime/environment.h refuses one; such a call has written nothing. The one
 * array whose texts may be empty is hold's `arguments`, since a program may take an empty argument; it still refuses
 * NULL. Memory running out never reads as a process that is gone or a record that is not live, so it never deletes a
 * record of a live process and never starts a second host. The answer arguments are required and the refusal may be
 * NULL for none. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_processes_definition {
    uint32_t size;
    void *context;
    /**
     * Makes the holder a holder of the background host, dropping holders that died, and starts the host detached when
     * no process recorded for it runs by its stamp.
     *
     * @return OK; MALFORMED; REFUSED when the holders or the lock cannot be used under the state, or the host cannot
     * be started; OUT_OF_MEMORY, having started nothing and recorded no holder. A host it started whose record then
     * cannot be written is stopped before it answers REFUSED, so no answer but OK leaves a host running unrecorded.
     */
    spisor_status (*hold)(void *context, const runtime_processes_hold_argument *argument,
                          runtime_processes_hold_answer *answer, spisor_refusal *refusal);
    /**
     * Drops the holder and every holder that died. The host is never signalled: it sees no live holder at its next
     * prune and stops itself.
     *
     * @return OK; MALFORMED; REFUSED when the holders or the lock cannot be used; OUT_OF_MEMORY, possibly having
     * dropped the holder and the dead ones, as a repeated release does.
     */
    spisor_status (*release)(void *context, const runtime_processes_holder_argument *argument,
                             runtime_processes_release_answer *answer, spisor_refusal *refusal);
    /**
     * One check of the background host: exit when another process is recorded as the host and its stamp is fresh, or
     * no holder is alive, otherwise drop the dead holders and stamp self alive. A recorded host whose stamp is stale
     * counts as no host, even when an unrelated process now has its pid. With no holder left the record is removed
     * before the lock is released, so a holder arriving next starts a new host rather than holding one about to exit.
     *
     * @return OK; MALFORMED; REFUSED when the holders or the lock cannot be used; OUT_OF_MEMORY, having changed nothing
     * and never answering exit for a host whose holders live.
     */
    spisor_status (*prune)(void *context, const runtime_processes_prune_argument *argument,
                           runtime_processes_prune_answer *answer, spisor_refusal *refusal);
    /**
     * Publishes that the session host is ready, or cannot serve, by writing state/processes/<host id>.ready.json
     * whole, naming its pid so a reader ignores a record an earlier run left.
     *
     * @return OK; MALFORMED, also for a refusal without its fix or beside an address and an authorization
     * without an address; REFUSED when the record
     * cannot be written; OUT_OF_MEMORY, having written nothing.
     */
    spisor_status (*ready)(void *context, const runtime_processes_ready_argument *argument, spisor_refusal *refusal);
    /**
     * Polls every 50 milliseconds for the readiness of the host naming the pid, ignoring one that names another, and one
     * that says only that its run is planned. It writes nothing.
     *
     * @return OK; MALFORMED; REFUSED as a published refusal was published, or naming the host when no record appears
     * in time; OUT_OF_MEMORY.
     */
    spisor_status (*await_ready)(void *context, const runtime_processes_await_argument *argument,
                                 runtime_processes_await_answer *answer, spisor_refusal *refusal);
    /**
     * Records what this process runs as a start of the host, stamped alive now, or stamps the record given again.
     *
     * @return OK; MALFORMED; REFUSED when the record given is no run record of the host, or the record cannot be
     * written; OUT_OF_MEMORY, having written no new record.
     */
    spisor_status (*record_run)(void *context, const runtime_processes_record_argument *argument,
                                runtime_processes_record_answer *answer, spisor_refusal *refusal);
    /**
     * What every live start runs, deleting each run record whose process is gone, which stopped being stamped without
     * saying when its process started, or which is not the shape of one, as the cache sweep does.
     *
     * @return OK; MALFORMED; OUT_OF_MEMORY, having deleted only records that were not live.
     */
    spisor_status (*live_runs)(void *context, const runtime_processes_live_argument *argument,
                               runtime_processes_live_answer *answer, spisor_refusal *refusal);
    /**
     * Deletes the run record given, or every run record of the host.
     *
     * @return OK; MALFORMED; REFUSED when the record is no run record of the host or a record cannot be deleted;
     * OUT_OF_MEMORY, having deleted nothing.
     */
    spisor_status (*remove_runs)(void *context, const runtime_processes_remove_argument *argument,
                                 spisor_refusal *refusal);
    void (*release_hold_answer)(void *context, runtime_processes_hold_answer *answer);
    void (*release_release_answer)(void *context, runtime_processes_release_answer *answer);
    void (*release_prune_answer)(void *context, runtime_processes_prune_answer *answer);
    void (*release_await_answer)(void *context, runtime_processes_await_answer *answer);
    void (*release_record_answer)(void *context, runtime_processes_record_answer *answer);
    void (*release_live_answer)(void *context, runtime_processes_live_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
    /**
     * Runs one declared action as a child process and waits for it, so an interface starts no process of its own: the
     * ACTION start hosts' layer_start answers, given a result path in the state's results folder named by this
     * process's id, a counter and 64 random bits, at which nothing stands; the child's standard output on the null
     * device, and its standard input too unless the action declares a secret, which it then reads there; its standard
     * error taken for `failure`, each secret of 8 characters or more in it replaced by `<name>`; its
     * environment the argument's, and on Windows CREATE_NO_WINDOW, so a caller with no console opens no console window.
     * Once the child exits the result file is read, for its result or why it failed, and deleted whatever happened. Safe to call from
     * several threads at once, each call naming a result file of its own. With a cancel, the child runs in a job object
     * of its own on Windows and leads a process group of its own elsewhere, so a request stops it and every process it
     * started that stayed in that job or group, and the run answers once they have ended. Where that is not known five
     * seconds after it began to end them, as when the system holds one in a call nothing ends, it answers all the same, its
     * exit code and `cancelled` as they would be, and a sentence says that something it started may still run. The same
     * holds for what is left of them when the child exits by itself. A descendant that asks to
     * leave (CREATE_BREAKAWAY_FROM_JOB on Windows, setsid or setpgid elsewhere) is let go on every OS. A request after
     * the child exited by itself stops nothing, and the run answers as it would without one.
     *
     * @return OK, also for a run that exited with a code other than 0, which `failure` describes; MALFORMED, also for a
     * loader that is no host id; REFUSED when the environment does not resolve to `cache` and `state`, no result name
     * free of what the results folder holds can be drawn, the plugin's installed manifest cannot be read or `input` is
     * no JSON object or its secrets are longer than 64 KiB, the start is refused as layer_start refuses it, the child
     * cannot be started, the cancel is given to another run that is running, or the result it wrote is not JSON;
     * OUT_OF_MEMORY, the result file removed whenever the child ran, unless memory stayed too short even to remove it,
     * when the cache sweep removes it a day later.
     */
    spisor_status (*run_action)(void *context, const runtime_processes_run_action_argument *argument,
                                runtime_processes_run_action_answer *answer, spisor_refusal *refusal);
    void (*release_run_action_answer)(void *context, runtime_processes_run_action_answer *answer);
    /**
     * Opens a cancel to give run_action, so a caller can stop an action from another thread: on quit, or when its user
     * cancels it.
     *
     * @return OK; MALFORMED for a cancel that is NULL; OUT_OF_MEMORY, having opened none.
     */
    spisor_status (*open_cancel)(void *context, runtime_processes_cancel **cancel, spisor_refusal *refusal);
    /**
     * Requests the cancel from any thread: the run holding it is stopped, its child and every process the child
     * started that stayed in its job or process group, before this returns, and a run given it later is stopped as
     * soon as its child starts. Requesting it again changes nothing.
     *
     * @return OK; MALFORMED for a cancel that is NULL.
     */
    spisor_status (*request_cancel)(void *context, runtime_processes_cancel *cancel, spisor_refusal *refusal);
    void (*release_cancel)(void *context, runtime_processes_cancel *cancel);
    /**
     * What running the action with this argument would change of what its plugin may reach, starting and changing
     * nothing. A caller shows it to the user and hands it back as `approved_reach`: run_action refuses such a change
     * otherwise, since a plugin's manifest alone never decides where its requests may go.
     *
     * @return OK; MALFORMED; REFUSED as run_action refuses the input, the manifest or the setting; OUT_OF_MEMORY.
     */
    spisor_status (*action_reach)(void *context, const runtime_processes_run_action_argument *argument,
                                  runtime_processes_reach_answer *answer, spisor_refusal *refusal);
    void (*release_reach_answer)(void *context, runtime_processes_reach_answer *answer);
} runtime_processes_definition;

/** The static runtime_processes_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_processes_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
