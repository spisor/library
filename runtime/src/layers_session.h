#ifndef RUNTIME_LAYERS_SESSION_H
#define RUNTIME_LAYERS_SESSION_H

#include "cJSON.h"
#include "launch_session.h"
#include "runtime/layers.h"
#include "said_queue.h"

/** @file A session as the `layers` service has it (runtime/layers.h): a launch session with everything it borrows. */

/**
 * An open session: `program`, whom it was opened for through the service, asked and told through `outside`, and what it
 * was opened with, copied; `plugins`, {id: version} of those its loader's settings enable that this start runs;
 * `starts`, the start of each layer; and `seen`, {language: {process, started?, endpoint?, run}} of what the looks so
 * far found. But for `launch` and `seen` nothing of it changes while it is open.
 */
struct runtime_layers_session {
    runtime_layers_caller program;
    runtime_caller outside;
    runtime_caller caller;
    runtime_said_queue said;
    runtime_launch_place place;
    char *loader_id;
    cJSON *registration;
    cJSON *plugins;
    cJSON *starts;
    cJSON *seen;
    launch_session launch;
    int is_open;
};

/**
 * What a session is opened with, borrowed for the call: `program`, whom it is opened for through the service, or with
 * that NULL `caller`, for a command of this library. `version` is what the program runs of the loader, NULL for what is
 * in use, and `plugins` {id: version} of what a start that switched the loader's versions already runs, NULL for one that
 * has not, since a second switch forgets what the first can be rolled back to. `is_told_again` is a command's: whether it
 * says at the end again what it said while the application ran. With `is_watched_later` the watch, which changes what is
 * read of the open session, begins only with runtime_watch_layers or runtime_hold_for_launched.
 */
typedef struct runtime_layers_opening {
    const runtime_layers_caller *program;
    const runtime_caller *caller;
    const cJSON *environment;
    const char *portable;
    const char *state;
    const char *cache;
    const char *loader_id;
    const char *version;
    const cJSON *plugins;
    int is_kept;
    int is_told_again;
    int is_watched_later;
} runtime_layers_opening;

typedef enum runtime_layers_end {
    RUNTIME_LAYERS_OPENED,
    RUNTIME_LAYERS_STOPPED,
    RUNTIME_LAYERS_FAILED
} runtime_layers_end;

/**
 * Opens the one session this process may have: OPENED with *session, freed with runtime_free_layers_session; STOPPED
 * once the caller asked for it; FAILED with *refusal set, or with it NULL when memory runs out. No layer is held then.
 */
runtime_layers_end runtime_open_layers(const runtime_layers_opening *opening, runtime_layers_session **session,
                                       cJSON **refusal);

/**
 * The front door as it stands, for a session not watched yet: {missing?: true, why?, address?, askedAddress?, authorization?, config?, access?}; NULL
 * when memory runs out. `config` and `access` are what its plugin.json says in the version its layer runs, or is to run
 * while there is no layer of it, absent where that says nothing or cannot be read. It holds the session's secret, so it
 * is freed with runtime_free_front_door.
 */
cJSON *runtime_layers_front_door_of(const runtime_layers_session *session);
void runtime_free_front_door(cJSON *front_door);

/** Begins the watch of an open session that is_watched_later. */
void runtime_watch_layers(runtime_layers_session *session);

/** Waits until the caller took everything the session said so far. */
void runtime_await_all_said(runtime_layers_session *session);

/** Whether this thread is inside one of the program's `say` or `asks_to_stop`, where a call would wait for itself. */
int runtime_is_inside_caller(void);

/**
 * Has every layer of the open session last as long as process, which started at started, 0 for not known, instead of one
 * it was held for before.
 */
void runtime_hold_layers_for(runtime_layers_session *session, double process, double started);

/** The same for the application a command started itself, whose hold begins the watch (is_watched_later). */
void runtime_hold_for_launched(runtime_layers_session *session, double process);

/**
 * Closes the session, once; one closed already is left as it is. 0 when memory ran out for a hold: the session is then
 * open still, though watched no more, and may be closed again.
 */
int runtime_close_layers(runtime_layers_session *session);

/** Closes the session when it is open and frees it, so this process may open another; NULL does nothing. */
void runtime_free_layers_session(runtime_layers_session *session);

#endif
