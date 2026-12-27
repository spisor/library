#ifndef RUNTIME_HOLDERS_H
#define RUNTIME_HOLDERS_H

#include <stddef.h>

#include "cJSON.h"
#include "spisor/status.h"

/**
 * The process running one background host and the processes holding it, each by its pid. alive_at is
 * when the host last said it runs, in epoch milliseconds, alive_awake the same on runtime_clock_milliseconds, by which its
 * age is told, and check_milliseconds how often it says so; pid and these are NaN where the file records null. process_start is when pid started, as what
 * started it answered while it held it (process_start.h), 0 or NaN when that is not known: by it a process that got the
 * id since is told apart, and by it alone may pid be ended before it wrote a record of its own. holder_starts says the
 * same of each holder, 0 where the system does not tell it, NULL for none: a holder counts as long as it is that
 * process, or, where its start is not known, as long as any has its id.
 */
typedef struct runtime_holders_record {
    double pid;
    double alive_at;
    double check_milliseconds;
    double *holders;
    size_t count;
    double process_start;
    double *holder_starts;
    double alive_awake;
} runtime_holders_record;

/** Has record say that its host runs now, at being the time to tell of it. */
void runtime_stamp_holders(runtime_holders_record *record, double at);

/** A record naming no process and no holder. */
runtime_holders_record runtime_no_holders(void);

void runtime_free_holders(runtime_holders_record *record);

/**
 * state/processes/<host_id> and extension, freed; NULL with *problem set (freed)
 * when host_id is no plain file name, or with *problem NULL when memory runs out.
 */
char *runtime_holders_path(const char *state, const char *host_id, const char *extension, char **problem);

#define RUNTIME_PROCESSES_FOLDER "processes"

/** state/processes, freed; NULL when memory runs out. */
char *runtime_processes_folder(const char *state);

/**
 * What value, a holders file read, records, into *record: no holders when it is NULL or not a holders record, an object
 * whose holders are all whole numbers above zero, each with its start. 0 when memory runs out.
 */
int runtime_holders_of(const cJSON *value, runtime_holders_record *record);

/** What the holders file at path records, as runtime_holders_of; no holders when there is no file. */
int runtime_read_holders(const char *path, runtime_holders_record *record);

/**
 * Records record at path as JSON.stringify({format, pid, started?, aliveAt, aliveAwake, checkMilliseconds, holders,
 * holderStarts})
 * and a newline, removing the file once it names neither a process nor a holder. OK; REFUSED when the file cannot be
 * written or removed; OUT_OF_MEMORY, having written nothing.
 *
 * @implNote Replaced at once, so a reader never sees half a record.
 */
spisor_status runtime_write_holders(const char *path, const runtime_holders_record *record);

/**
 * A holders record naming a host about to be started, its tree and a buffer wide enough for its text whatever the
 * host's pid and stamp, so recording the host once it runs allocates nothing beyond replacing the file.
 */
typedef struct runtime_holders_draft {
    cJSON *tree;
    char *text;
    size_t capacity;
} runtime_holders_draft;

/** Drafts record as it reads once a host it starts is its host, never stamped yet. 0 when memory runs out. */
int runtime_draft_started_host(const runtime_holders_record *record, runtime_holders_draft *draft);

/** Fills the drafted host's pid, its start and the time now, and prints the draft's text, allocating nothing. */
int runtime_print_started_host(runtime_holders_draft *draft, double pid, double process_start);

/** Records the printed draft at path, replaced at once as runtime_write_holders replaces it. OK; REFUSED. */
spisor_status runtime_write_holders_draft(const char *path, const runtime_holders_draft *draft);

void runtime_free_holders_draft(runtime_holders_draft *draft);

/** Drops every holder whose process is no longer alive, and every one equal to dropped. */
void runtime_keep_live_holders(runtime_holders_record *record, double dropped);

/** Adds holder at the end. 0 when memory runs out. */
int runtime_add_holder(runtime_holders_record *record, double holder);

#endif
