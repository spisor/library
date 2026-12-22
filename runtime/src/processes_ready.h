#ifndef RUNTIME_PROCESSES_READY_H
#define RUNTIME_PROCESSES_READY_H

#include "cJSON.h"

/**
 * What a session host publishes: that host_id, running as pid, is ready with environment, an object of strings the
 * application is started with (NULL for none), or, with refused and fix, that it cannot serve, environment then NULL,
 * or, with planned 1 and the rest NULL, that its run is planned and recorded, so a later layer may start beside it.
 */
typedef struct runtime_processes_publication {
    const char *state;
    const char *host_id;
    double pid;
    const cJSON *environment;
    const char *refused;
    const char *fix;
    int planned;
} runtime_processes_publication;

/**
 * processes' ready: publishes the publication by writing state/processes/<host_id>.ready.json whole, as {pid,
 * publishedAt, environment} for a ready host, {pid, publishedAt, refused, fix} for a refused one and {pid, publishedAt,
 * planned: true} for a planned one, publishedAt the time it was written in milliseconds. A host publishes
 * on every start, so a launch can tell a host that has nothing to publish from one that has not finished starting.
 * 1 when written; 0 with *refusal set when it could not be, or NULL when memory ran out.
 *
 * @implNote Replaced at once, so a reader never sees half a record, and the record names its pid, so
 * a reader ignores one an earlier run left.
 */
int runtime_processes_ready(const runtime_processes_publication *publication, cJSON **refusal);

/**
 * Publishes, as processes.ready does, that the session host host_id running as this process cannot serve,
 * refused and fix being refusal's message and fix. 1 when the record was written.
 */
int runtime_publish_ready_refusal(const char *state, const char *host_id, const cJSON *refusal);

/**
 * processes' awaitReady: polls every 50 milliseconds for the record of host_id naming pid, ignoring one that names
 * another, and a planned one unless planned_suffices, and answers {environment} from it, empty for a planned one; a
 * published refusal is refused as it was published, and a record that does not appear within timeout milliseconds is
 * refused naming the host.
 */
cJSON *runtime_processes_await_ready(const char *state, const char *host_id, double pid, double timeout,
                                     int planned_suffices, cJSON **refusal);

/**
 * Polls as processes' awaitReady does for a ready or refused record of host_id, whichever process wrote it, published
 * no earlier than since, the time in milliseconds a session began: 1 once it is ready; 0 with *refusal set to the
 * published refusal, or naming the host once timeout milliseconds pass with none, or NULL when memory runs out.
 */
int runtime_processes_await_ready_since(const char *state, const char *host_id, double since, double timeout,
                                        cJSON **refusal);

#endif
