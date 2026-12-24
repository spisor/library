#ifndef RUNTIME_SESSION_LAYERS_H
#define RUNTIME_SESSION_LAYERS_H

#include "cJSON.h"

/**
 * @file
 * What the layers of one session tell each other: a layer that crosses into others publishes, in every ready record of
 * its run, `session`: {listens?, imports, required, run, build, uncrossed?, unreached?, unasked?}, the endpoint it listens at, absent for one
 * that serves nothing, the endpoints it connected to, those of them its plugins cannot do without, what it runs, a text
 * that is another once any of that was installed anew, true for one whose program is too old to do either,
 * and {<language>: start} of the runs it refused to serve without, as they did not answer it or as it had not what it
 * takes to ask them. An
 * endpoint is named anew for every run that listens, so it names that run, and a layer belongs to a session when the
 * endpoints it names are those the session's wire record holds.
 */

/**
 * A layer as it runs now: its process, NaN when none does, and the ready record that process wrote, NULL for none; when
 * that started, as what started it noted, and since, when it last said that it runs, or was started, NaN for unknown.
 */
typedef struct runtime_session_layer {
    double pid;
    cJSON *record;
    double started;
    double since;
} runtime_session_layer;

/**
 * Reads the layer held under identity: 1, or 0 when memory runs out, the layer then naming nothing. Freed with
 * runtime_free_session_layer.
 */
int runtime_read_session_layer(const char *state, const char *identity, runtime_session_layer *layer);

/**
 * A layer's process that is started but wrote no ready record yet: when it started, as what started it noted while it
 * held it, and since, the time of runtime_now_milliseconds it was started at.
 */
typedef struct runtime_unspoken_start {
    double pid;
    double started;
    double since;
} runtime_unspoken_start;

/**
 * Whether the process last started for the layer of identity still runs without a record of its own, however long ago
 * that was, *start then who it is; 0 also when its start is not known or memory runs out, *out_of_memory then set.
 */
int runtime_find_unspoken_start(const char *state, const char *identity, runtime_unspoken_start *start,
                                int *out_of_memory);

/**
 * Whether a process still running, other than holder, holds the layer of identity, or who does cannot be read; -1 when
 * memory runs out.
 */
int runtime_is_held_by_others(const char *state, const char *identity, double holder);

/** Whether the running process holder holds the layer of identity, or no layer of it is recorded; 1 out of memory. */
int runtime_is_held_by(const char *state, const char *identity, double holder);

void runtime_free_session_layer(runtime_session_layer *layer);

/**
 * Whether the process that wrote the ready record record still runs, no matter whether it says so lately: judged by its
 * start too, so not by another process given its id since.
 */
int runtime_is_writer_running(const cJSON *record);

/** The `session` the layer published, NULL when it crosses into no other or published none yet. */
const cJSON *runtime_layer_session(const runtime_session_layer *layer);

/** Whether the layer published that it cannot serve. */
int runtime_is_layer_refused(const runtime_session_layer *layer);

/** Whether the layer published that it is ready. */
int runtime_is_layer_ready(const runtime_session_layer *layer);

/** Whether the layer's socket or pipe still stands once it is ready; a process that ends lets go of it before it is gone. */
int runtime_is_layer_listening(const runtime_session_layer *layer);

/**
 * Whether the layer runs, was not refused, and listens and connects where endpoints, the wire record's {language:
 * endpoint}, NULL for none, says the session's layers do, language being its own, its socket or pipe still standing
 * once it is ready. So one that lost a layer it imports from, whose endpoint the next run of it names anew, is not
 * whole. One that runs and wrote no record yet is: it takes its endpoint from that same record. Whether a layer belongs
 * to a session is asked here alone, since two judges would have one layer wait where another does not listen.
 */
int runtime_is_layer_whole(const runtime_session_layer *layer, const char *language, const cJSON *endpoints);

/** The process that wrote the ready record of identity as {pid, session}, whichever runs now; NULL for none. */
cJSON *runtime_read_ready_record(const char *state, const char *identity, int *out_of_memory);

/** Whether the layer, running, cannot do without what it imports from endpoint. */
int runtime_requires_endpoint(const runtime_session_layer *layer, const char *endpoint);

/**
 * Whether a process still running, held or not, wrote identity's ready record and imports from endpoint; taken to when
 * memory runs out, so no layer leaves another for that.
 */
int runtime_imports_from(const char *state, const char *identity, const char *endpoint);

#endif
