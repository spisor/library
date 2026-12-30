#ifndef RUNTIME_RUN_RECORDS_H
#define RUNTIME_RUN_RECORDS_H

#include "cJSON.h"

#include "prepared_undo.h"
#include "spisor/status.h"

/** How often a start stamps its run record alive unless told otherwise, as a background host's holders are. */
#define RUNTIME_DEFAULT_CHECK_MILLISECONDS 5000.0

/**
 * Records that this process runs run as a start of host_id, as
 * JSON.stringify({pid, aliveAt, checkMilliseconds, run}) and a newline in its own file under
 * state/bundles/runs/<host_id>/, and answers that file's path, freed, with *removal prepared before the file was
 * written so a caller that cannot go on removes it without allocating, and releases it either way. NULL, with nothing
 * to release, when host_id is no plain file name or the file cannot be written, and NULL with *out_of_memory set to 1
 * when memory runs out.
 *
 * @implNote One file per start, named by the process id and a number no other start of this process
 * takes, so two starts of one host on different versions never overwrite each other's: a sweep keeps
 * every version any live start names. The language layer stamps it again on its own timer and removes
 * it when the start stops.
 */
char *runtime_record_run(const char *state, const char *host_id, const cJSON *run, double check_milliseconds,
                         spisor_prepared_path *removal, int *out_of_memory);

/**
 * As runtime_record_run, for a start that runs action, the id of the plugin whose action it is, and nothing else: the
 * record names it as its `action`. NULL as action records a start of any other kind.
 *
 * @implNote What an action runs stays installed as long as it does, but it is no session: what is started beside it
 * need not keep to its versions. A record without the member counts as a session's.
 */
char *runtime_record_action(const char *state, const char *host_id, const cJSON *run, const char *action,
                            spisor_prepared_path *removal, int *out_of_memory);

/**
 * Whether record is the path of one run record of host_id, a .json file named directly inside its
 * folder under state/bundles/runs/, as runtime_record_run answers it; 0 with *out_of_memory set to 1 when memory
 * ran out finding out, and to 0 otherwise.
 */
int runtime_is_run_record_of(const char *state, const char *host_id, const char *record, int *out_of_memory);

typedef enum runtime_run_stamp {
    RUNTIME_RUN_STAMPED,
    RUNTIME_RUN_NOT_A_RECORD,
    RUNTIME_RUN_UNWRITABLE,
    RUNTIME_RUN_OUT_OF_MEMORY
} runtime_run_stamp;

/**
 * Stamps the run record at record alive again at `*now`, NULL for the current time, as runtime_record_run or
 * runtime_record_action wrote it, making its folder again when a removal took it. NOT_A_RECORD, writing nothing, when
 * record is no run record of host_id.
 */
runtime_run_stamp runtime_stamp_run(const char *state, const char *host_id, const char *record, const cJSON *run,
                                    double check_milliseconds, const double *now);

/**
 * What every live start of any host runs, as an array of id-to-version objects in host and file name
 * order, deleting each run record whose process is gone, or which is not the shape of one. A process is the one of the
 * record's `pid` that started at its `started`, however old the stamp is; where either start is not known, a record that
 * stopped being stamped for three of its intervals is of a process that is gone. NULL when memory runs out. *has_newer tells whether a newer version wrote
 * one of them: it is kept and counts as live, and what it runs is not known.
 *
 * @implNote This is the format's one reader: the cache sweep keeps what it answers.
 */
cJSON *runtime_live_runs(const char *state, double now, int *has_newer);

/** As runtime_live_runs, without what the starts run that runtime_record_action recorded for an action. */
cJSON *runtime_live_runs_but_actions(const char *state, double now, int *has_newer);

/**
 * {id: version}, what the live start of host_id in process runs, as runtime_live_runs reads the records; NULL when none
 * is recorded, or with *out_of_memory set.
 */
cJSON *runtime_run_of_process(const char *state, const char *host_id, double process, int *out_of_memory);

/**
 * The ids of the hosts a live start runs, as runtime_live_runs reads the records, with the ids of the processes that run
 * them in *processes, an array the caller frees; both NULL when memory runs out.
 */
cJSON *runtime_running_hosts(const char *state, double now, cJSON **processes);

/** Whether a newer version's start of host_id runs; -1 when memory runs out. */
int runtime_has_newer_run(const char *state, const char *host_id);

/** Deletes every run record of host_id; a host with none counts as removed. REFUSED, or OUT_OF_MEMORY. */
spisor_status runtime_remove_run_records(const char *state, const char *host_id);

/**
 * Deletes the run record at record: SPISOR_REFUSED when it is no run record of host_id or could not be deleted,
 * SPISOR_OUT_OF_MEMORY when memory runs out.
 */
spisor_status runtime_remove_run_record(const char *state, const char *host_id, const char *record);

#endif
