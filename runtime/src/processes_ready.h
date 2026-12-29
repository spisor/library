#ifndef RUNTIME_PROCESSES_READY_H
#define RUNTIME_PROCESSES_READY_H

#include "cJSON.h"

/** What a run that leaves is given for its plugins to end, by who waits for it and by itself. */
#define RUNTIME_LEAVING_MILLISECONDS 10000.0

/** The waits of a publication whose layer waits for the loader's plugins to change, not for another session. */
#define RUNTIME_WAITS_FOR_PLUGINS 2

/**
 * What a session host publishes: that host_id, running as pid, is ready, its front door reached by front_door, as
 * runtime_front_door says, NULL for none, or, with refused and fix, that it cannot serve, front_door then NULL,
 * or, with planned 1 and the rest NULL, that its run is planned and recorded, so a later layer may start beside it.
 * session is what a layer crossing into others tells them of itself (session_layers.h) and warnings an array of texts
 * the launch shows its user, NULL for none, beside any of them. waits is 1 beside a refusal of a layer that only came too
 * late for the session that runs, which goes on without it, and RUNTIME_WAITS_FOR_PLUGINS beside that of one no session
 * can have until the loader's plugins change. asks_entry is 1 when the front door lets in only who has the session's
 * secret, which a launch adds to the address (session_entry.h).
 */
typedef struct runtime_processes_publication {
    const char *state;
    const char *host_id;
    double pid;
    const cJSON *front_door;
    const char *refused;
    const char *fix;
    int planned;
    const cJSON *session;
    const cJSON *warnings;
    int waits;
    int asks_entry;
} runtime_processes_publication;

/**
 * processes' ready: publishes the publication by writing state/processes/<host_id>.ready.json whole, as {pid, started,
 * publishedAt, publishedAwake, frontDoor?, asksEntry?} for a ready host, {pid, started, publishedAt, publishedAwake,
 * refused, fix, waits?, stays?} for a refused one and {pid, started, publishedAt, publishedAwake, planned: true} for a
 * planned one, started what runtime_process_start answers of pid, absent where it answers nothing, publishedAt the time
 * it was written in milliseconds and publishedAwake the same on runtime_clock_milliseconds, by which its age is told, with
 * session and
 * warnings when the publication carries them. A host publishes on every start, so a launch can tell a host that has
 * nothing to publish from one that has not finished starting. 1 when written; 0 with *refusal set when it could not be,
 * or NULL when memory ran out.
 *
 * @implNote Replaced at once, so a reader never sees half a record, and the record names its pid, so
 * a reader ignores one an earlier run left.
 */
int runtime_processes_ready(const runtime_processes_publication *publication, cJSON **refusal);

/**
 * Publishes, as processes.ready does, that the session host host_id running as this process cannot serve,
 * refused, fix and waits being refusal's message, fix and waits with stays. 1 when the record was written.
 */
int runtime_publish_ready_refusal(const char *state, const char *host_id, const cJSON *refusal);

/**
 * processes' awaitReady: polls every 50 milliseconds for the record of host_id naming pid, ignoring one that names
 * another, and a planned one, and answers {frontDoor?} from it; a published refusal is refused as it was published,
 * and a record that does not appear within timeout milliseconds is refused naming the host.
 */
cJSON *runtime_processes_await_ready(const char *state, const char *host_id, double pid, double timeout,
                                     cJSON **refusal);

/**
 * Removes the ready record of host_id that the process pid wrote, unless it says why that process could not serve, so
 * that whoever reads it next finds no layer rather than one that has ended.
 */
void runtime_withdraw_ready(const char *state, const char *host_id, double pid);

#endif
