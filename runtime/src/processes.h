#ifndef RUNTIME_PROCESSES_H
#define RUNTIME_PROCESSES_H

#include "cJSON.h"
#include "process_start.h"

/**
 * @file
 * The processes service's functions, for its definition: each takes an absolute state and, where it takes one, a
 * plain host id, and answers its result, or NULL with *refusal set to {message, fix}, or with it NULL when memory
 * runs out.
 */

/**
 * What processes' hold holds: holder, a pid above zero, holds background host host_id under state; replaced, the
 * process a new one takes the place of though it still runs, 0 for none, which sees at its next prune that another runs
 * the host and stops itself.
 */
typedef struct runtime_processes_hold_request {
    const char *state;
    const char *host_id;
    double holder;
    runtime_detached_start start;
    double replaced;
} runtime_processes_hold_request;

/**
 * processes' hold: makes the request's holder a holder of its host, dropping holders that died, and starts the host
 * detached through start when no process recorded for it runs (host_life.h); answers {pid, started}, with outsideJob
 * beside a started one (false only when a Windows job the caller runs in forbade breaking away from it). A start
 * with no directory runs in state, so the host never holds a folder of the user's; one that is not absolute is
 * refused.
 */
cJSON *runtime_processes_hold(const runtime_processes_hold_request *request, cJSON **refusal);

/**
 * Makes holder a holder of host_id as processes' hold does, but only while a process runs it: 1 with *pid that process,
 * so it cannot leave for want of a holder from then on, or 0 when none runs it, holder then holding nothing. 0 with
 * *refusal set when the holders cannot be read or written, and with *out_of_memory set when memory runs out.
 */
int runtime_processes_join(const char *state, const char *host_id, double holder, double *pid, int *out_of_memory,
                           cJSON **refusal);

/**
 * Takes self from the record of host_id while its holders stay recorded, so the next to hold it starts a new process
 * rather than join one that is ending; nothing when another process is recorded.
 */
void runtime_processes_step_down(const char *state, const char *host_id, double self);

/**
 * Stamps the record of host_id as its process self does at each turn, for one about to say that it is ready and to have
 * its first; nothing when another process is recorded, or when the record cannot be written.
 */
void runtime_processes_say_running(const char *state, const char *host_id, double self);

/**
 * processes' release: drops holder, and every holder that died, from background host host_id; answers {holders},
 * the ones left. The host is never signalled: it sees no live holder at its next prune and stops itself.
 */
cJSON *runtime_processes_release(const char *state, const char *host_id, double holder, cJSON **refusal);

/**
 * One prune of background host host_id, whose process is self: at `*now`, or at the current time when `now` is NULL,
 * so a caller passing its own time never has the clock read, the holders lock's age included; a check_milliseconds of
 * 0 takes its default; needed not 0 for a host another process still depends on, which then stays though nobody holds it.
 */
typedef struct runtime_processes_prune_request {
    const char *state;
    const char *host_id;
    double self;
    const double *now;
    double check_milliseconds;
    int needed;
} runtime_processes_prune_request;

/**
 * processes' prune, one check of the background host its language layer makes every check_milliseconds (5000 by
 * default): answers {exit: true} when no holder is alive, and {exit: true, replaced: true} when another process is
 * recorded as the host and its stamp is fresh; otherwise drops the dead holders, stamps self alive at the request's time
 * and answers {exit: false}. A recorded host whose stamp is stale counts as no host, so a host that crashed or ended
 * never ends the next one, nor does an unrelated process given its pid.
 *
 * @implNote With no holder left the record is removed before the lock is released, so a holder
 * arriving next starts a new host rather than holding one that is about to exit.
 */
cJSON *runtime_processes_prune(const runtime_processes_prune_request *request, cJSON **refusal);

/**
 * A run of host_id to record: run, an object of item ids to versions; check_milliseconds, 0 for 5000; record, a path
 * an earlier recording answered, or NULL for a new record; now, the time a stamp of record is alive at, NULL for the
 * current time, which a new record always takes.
 */
typedef struct runtime_processes_record_request {
    const char *state;
    const char *host_id;
    const cJSON *run;
    double check_milliseconds;
    const char *record;
    const double *now;
} runtime_processes_record_request;

/**
 * processes' recordRun: records that this process runs run as a start of host_id, stamped alive now; answers
 * {record}, its path. With record it stamps that record again instead, which the start's timer does every
 * check_milliseconds until it removes it.
 */
cJSON *runtime_processes_record_run(const runtime_processes_record_request *request, cJSON **refusal);

/**
 * processes' liveRuns: answers {runs}, what every live start of any host runs at now, 0 for the current time,
 * deleting each run record whose process is gone or stopped stamping, as the cache sweep does.
 */
cJSON *runtime_processes_live_runs(const char *state, double now, cJSON **refusal);

/** processes' removeRuns: deletes the run record record, or every run record of host_id without it; 1 when done. */
int runtime_processes_remove_runs(const char *state, const char *host_id, const char *record, cJSON **refusal);

#endif
