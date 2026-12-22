#ifndef RUNTIME_HOST_RUN_SESSION_H
#define RUNTIME_HOST_RUN_SESSION_H

#include "cJSON.h"
#include "host_run.h"

/**
 * @file
 * A SERVE run among the other layers of its session, when its plan crosses into them: it waits for the layers it
 * imports from, finds whether each of its crossings can be called, and stays while a layer importing from it runs. The
 * host program connects to each layer once and never again, so calls to one that ended fail from then on. The run goes on
 * all the same when its plugins have other providers, and for as long as a launch repairs the lost layer or gave it up
 * and said so (session_repairs.h); else it ends, so its application is refused rather than served without a word.
 */

/** How often a run that crosses looks at the layers it depends on. */
#define RUNTIME_SESSION_WATCH_MILLISECONDS 1000

/** The run's `plan.crossings`, NULL for a run that crosses into no other layer or whose program cannot carry them. */
const cJSON *runtime_run_crossings(const runtime_host_run *run);

/** What the run publishes of itself to the session's other layers, NULL for one planned no crossing. */
const cJSON *runtime_run_session(const runtime_host_run *run);

/** Whether another run may take this one's place, as it crosses into other layers or was started while one was away. */
int runtime_is_run_replaceable(const runtime_host_run *run);

/** Has the run go on without its crossings, its program being too old for them; 0 when memory runs out. */
int runtime_run_uncrossed(runtime_host_run *run);

/** Publishes, when the run serves beside other layers, that it cannot. */
void runtime_publish_run_refusal(const runtime_host_run *run, const char *message, const char *fix);

/**
 * Publishes that the run is planned, first waiting for the process this one replaces to end, then waits for every layer
 * the run imports from to be ready; 0 with *refusal set when one is refused or ends before it was, or once nobody holds
 * the run, language naming its layer, or with it NULL when memory runs out. An in-process run publishes nothing and
 * waits for no process before it, and is refused when a layer it imports from does not run, as whoever formed the
 * session waited for that.
 *
 * @implNote No time of its own bounds the wait: a launch holds the run for as long as it waits, and gives its hold up
 * at its one deadline or once any layer ended.
 */
int runtime_run_meets_session(runtime_host_run *run, const char *language, cJSON **refusal);

/**
 * Asks each layer the run imports from what it offers: 1 with *warnings an array naming each capability not offered
 * whose consumers have a provider of their own language, freed by the caller, NULL for none; 0 with *refusal set for
 * the first not offered whose consumers have none, or with it NULL when memory runs out.
 */
int runtime_run_crosses(const runtime_host_run *run, cJSON **warnings, cJSON **refusal);

/** What became of a run's session since it was last looked at. */
typedef enum runtime_session_change {
    RUNTIME_SESSION_KEPT,
    /** Another process runs this layer now. */
    RUNTIME_SESSION_REPLACED,
    /** A layer the run imports from ended, *lost its language, and the run goes on without it. */
    RUNTIME_SESSION_LESS,
    /** A layer the run cannot do without ended, *lost its language, and nobody repairs it. */
    RUNTIME_SESSION_LOST
} runtime_session_change;

runtime_session_change runtime_run_watches_session(runtime_host_run *run, const char **lost);

/** Whether run is in-process and its plugins would import from another layer, whether that runs or not. */
int runtime_run_joins_layers(const runtime_host_run *run);

/**
 * Whether a layer such a run would import from now listens where the run did not connect as it started, *language then
 * that layer's, the run's; 0 with *out_of_memory set when memory runs out. A layer that ended and is not back yet
 * counts for nothing: calls to it fail until it is.
 */
int runtime_run_has_new_layer(const runtime_host_run *run, const char **language, int *out_of_memory);

/** Whether a layer that runs imports from this one, which then stays for it. */
int runtime_is_run_needed(const runtime_host_run *run);

#endif
