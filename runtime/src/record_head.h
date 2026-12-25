#ifndef RUNTIME_RECORD_HEAD_H
#define RUNTIME_RECORD_HEAD_H

#include "cJSON.h"

/**
 * @file
 * The head every record of a running process begins with: who holds a run, that it is ready, what it runs, and what an
 * install keeps. It is frozen: whatever a later format does with the rest, it keeps these three members, by these names
 * and with this meaning, so every version can tell whether who wrote a record still runs, though it understands nothing
 * else of it.
 *
 * - `format`, a whole number, 1 today; a record without it is of format 1.
 * - `pid`, the process the record is about by the system's own id. Null, missing or anything but a number is no process,
 *   so such a record is stale and never one that still runs.
 * - `started`, when that process started, as runtime_process_start counts, left out when that is not known. What it counts
 *   is as frozen as its name: a version that counted otherwise would take every running process for a gone one.
 *
 * A file that is empty or cut off is no record at all.
 *
 * `started` is, on Windows and macOS, microseconds since 1970. On Linux it is the 22nd field of `/proc/<pid>/stat`, the clock
 * ticks from the system's start to the process's, plus 2 to the power of 36 times the number the first four hexadecimal
 * digits of `/proc/sys/kernel/random/boot_id` make, 0 where there is no such file.
 *
 * As frozen as the head is where an older version looks for these records and what keeps one from changing while it does,
 * since it finds nothing that moved and says nothing of it:
 *
 * - each is one JSON object in a file of its own, at `<state>/processes/<id>.json` for who holds a run,
 *   `<state>/processes/<id>.ready.json` for its being ready, `<state>/bundles/runs/<host id>/<name>.json` for what a start
 *   runs, and `<state>/bundles/installs/<name>.json` for what an install keeps;
 * - `<id>` is the loader's id for its front door, and `<loader id>.<language>` for another layer, the language without a dot;
 * - `<state>/processes/<loader id>.launch.lock`, an operating system's lock on the open file (spisor/lock.h), is held by
 *   who starts a loader's layers or removes the loader, and `<state>/processes/<id>.lock` (holders_lock.h) by who changes
 *   the record of who holds a run.
 *
 * What a version does with a record of a newer format follows from the head alone. While the process runs, the record is
 * kept as it is, and a launch beside it refuses to start. Once it is gone the record is stale like one of its own: it
 * blocks nobody and is written over or deleted where a stale one is. That is the one exception to never deleting what a
 * newer version wrote.
 */

#define RUNTIME_LAUNCH_LOCK_EXTENSION ".launch.lock"
#define RUNTIME_HOLDERS_LOCK_EXTENSION ".lock"

/** Adds the head to a record that is still empty, started 0 or NaN for not known; 0 when memory runs out. */
int runtime_add_record_head(cJSON *record, double pid, double started);

/**
 * Whether a newer version wrote the record and the process it names runs, or may, as one that does not say when it
 * started. Every judgement of a newer record is this one: whether to launch, repair, end, wait, sweep or install.
 */
int runtime_is_newer_running(const cJSON *record);

/** The head of a record alone, all that is understood of a newer one; NULL when memory runs out. */
cJSON *runtime_record_head_of(const cJSON *record);

/**
 * Whether a newer version runs any part of host_id's session, by the records under state's processes folder, with
 * *refusal then saying so and what helps; -1 when memory runs out.
 */
int runtime_is_newer_session_running(const char *state, const char *host_id, cJSON **refusal);

/** That a newer version runs host_id, and what helps; NULL when memory runs out. */
cJSON *runtime_newer_session_refusal(const char *host_id);

#endif
