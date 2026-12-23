#ifndef RUNTIME_PUBLIC_SESSION_H
#define RUNTIME_PUBLIC_SESSION_H

/**
 * @file
 * runtime's `session`: what a plugin may know of the others its session was to run, answered in each plugin's scope under
 * the id RUNTIME_SESSION_SERVICE. A session goes on without a plugin that is slow, ended or cannot start, and the host
 * then hands a consumer only the implementations that are there, so a plugin that must know whether one is missing asks
 * here. No library declares it and no function answers it: a scope makes one for each plugin, described by runtime's
 * description of runtime_session.
 *
 * A size-prefixed struct is read only up to its `size`. An answer and a refusal filled with storage keep the scope and
 * this definition alive until they are released through it. Every operation may be called from any thread.
 */

#include <stddef.h>
#include <stdint.h>

#include "spisor/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The id a scope answers runtime_session under. */
#define RUNTIME_SESSION_SERVICE "session"

/** How a plugin of the session stands. Append-only: a published value keeps its number. */
typedef enum runtime_session_state {
    RUNTIME_SESSION_SERVES = 1,
    RUNTIME_SESSION_STARTING = 2,
    /** Still starting after the window opened without it; it joins once it is ready. */
    RUNTIME_SESSION_LATE = 3,
    /** Its layer ended, or was not reached, and is started or asked again. */
    RUNTIME_SESSION_PAUSED = 4,
    /** It is ready, but the run of the plugin that asks is not connected to it yet. */
    RUNTIME_SESSION_NOT_REACHED = 5,
    RUNTIME_SESSION_GIVEN_UP = 6,
    RUNTIME_SESSION_COULD_NOT_START = 7,
    /** It takes no part in this session for another reason. */
    RUNTIME_SESSION_LEFT_OUT = 8,
    /** Enabled or installed after the session began, which keeps what it began with. */
    RUNTIME_SESSION_ENABLED_SINCE = 9
} runtime_session_state;

/**
 * One plugin: its `id`, its `state`, and what a caller that needs no more reads of it:
 * `is_serving`, `is_awaited`, 1 for one that may come without anybody doing something, `is_next_session`, 1 for one
 * enabled since. `reason` is one line for the user's screen, in the words the window was told where it was told any. It
 * may hold paths and a plugin's own words, so it is sent to nobody else.
 */
typedef struct runtime_session_plugin {
    const char *id;
    /** A runtime_session_state. */
    uint32_t state;
    uint32_t is_serving;
    uint32_t is_awaited;
    uint32_t is_next_session;
    const char *reason;
} runtime_session_plugin;

/**
 * The plugins asked for: those whose manifest names `service` among the capabilities or the services it provides. First
 * shape ends at `service`.
 */
typedef struct runtime_session_question {
    uint32_t size;
    const char *service;
} runtime_session_question;

/**
 * The plugins, those the session began with first and then those enabled since, each in the order of their ids; none
 * when there is none of either that provides the service. First shape ends at `storage`.
 */
typedef struct runtime_session_plugins {
    uint32_t size;
    const runtime_session_plugin *plugins;
    size_t plugin_count;
    void *storage;
} runtime_session_plugins;

/** What one plugin may ask of its session. The refusal may be NULL for none. First shape ends at `release_refusal`. */
typedef struct runtime_session {
    uint32_t size;
    void *context;
    /**
     * Every plugin the session was to run that provides the service, as each stands at the call. @blocking it reads the
     * files the session keeps.
     *
     * @return OK; MALFORMED for a question without a service or an answer that is not empty; REFUSED, saying why, when it
     * cannot be told which there are or how one stands, which is never answered as none, outside a session, as in an
     * action's run, and once the scope was released; OUT_OF_MEMORY.
     */
    spisor_status (*providers_of)(void *context, const runtime_session_question *argument,
                                  runtime_session_plugins *answer, spisor_refusal *refusal);
    void (*release_plugins)(void *context, runtime_session_plugins *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_session;

#ifdef __cplusplus
}
#endif

#endif
