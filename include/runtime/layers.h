#ifndef RUNTIME_PUBLIC_LAYERS_H
#define RUNTIME_PUBLIC_LAYERS_H

/**
 * @file
 * runtime's `layers` service: the layers of one session of a loader, the processes the user's plugins run in,
 * held by the program that runs the loader's application, and the front door one of them holds. A size-prefixed struct
 * is read only up to its `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for the call; what an answer
 * or a refusal points at is the provider's until the release for its kind.
 *
 * A session takes one call at a time, `hold_for` and `release_session` included, from whichever thread, and none from inside
 * the program's own `say` and `asks_to_stop`: such a call is REFUSED, since it would wait for itself. A process has one
 * session at a time, and a second is refused. No signal handler is installed: a program that wants to end a wait says so
 * through its caller's `asks_to_stop`.
 *
 * The program keeps a run record of its own for as long as it runs (`processes.2`'s `record_run`), of itself and what it runs.
 * `open` leaves none of the program's: the one it writes as it switches versions is gone when it returns, and an update
 * may replace what a program without one still uses.
 */

#include <stddef.h>
#include <stdint.h>

#include "runtime/definition.h"
#include "runtime/environment.h"
#include "spisor/status.h"
#include "spisor/value.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What a wait is for: that the session opens and is held, or that a layer nobody holds ends its plugins. */
typedef enum runtime_layers_wait { RUNTIME_LAYERS_WAIT_OPENING, RUNTIME_LAYERS_WAIT_LEAVING } runtime_layers_wait;

/**
 * Whom a session is opened for, made by the program in its own language. The struct is copied; `context` is the
 * program's and stays valid until the session's release has returned. `say` is called on a thread of the session's own,
 * one entry at a time, and `asks_to_stop` on the thread that opens, holds or closes the session and on the one that
 * watches it, never on both at once, but also while a `say` has not returned. First shape ends at `asks_to_stop`.
 */
typedef struct runtime_layers_caller {
    uint32_t size;
    void *context;
    /**
     * One entry the user is to read, neither text with a line end or anything a terminal acts on. `open` and `close`
     * return once everything said before was taken, so a program whose output nobody reads may let it wait: its own
     * session waits then, and no other launch of the loader does.
     *
     * @param line Required.
     * @param fix what the user can do about it, NULL for nothing.
     * @param is_passing 1 for an entry that is over once it was read, as that a wait goes on, so it is not told again;
     * else 0.
     * @return OK. The answer is advisory.
     */
    spisor_status (*say)(void *context, const char *line, const char *fix, uint32_t is_passing);
    /**
     * Whether such a wait is to end now, asked at least every 100 ms while one goes on, but for the at most 2 seconds a
     * layer that was killed takes to be gone. It only reads and returns at once.
     *
     * @param wait a `runtime_layers_wait`.
     * @return REFUSED to end the wait; OK, and anything else, goes on waiting.
     */
    spisor_status (*asks_to_stop)(void *context, uint32_t wait);
} runtime_layers_caller;

/** An open session, opaque, alive until the definition's `release_session` frees it. */
typedef struct runtime_layers_session runtime_layers_session;

/**
 * The session of `loader`, the id it is registered under, at the `version` this program is, for the places and the user
 * of `environment`, handed in as the program got it: what a launch around this one set in it is taken out first, as
 * `users_environment` does.
 * `is_kept` is 1 for a session held for an application this program did not start, so that no entry tells of Ctrl+C,
 * and else 0. First shape ends at `is_kept`.
 */
typedef struct runtime_layers_open_argument {
    uint32_t size;
    const char *loader;
    const char *version;
    const char *portable;
    const char *state;
    const char *cache;
    const runtime_variable *environment;
    size_t environment_count;
    uint32_t is_kept;
} runtime_layers_open_argument;

/**
 * The front door as `open` found it. `is_missing` is 1 for a loader that has one which the session goes on without, and
 * `why_missing` says why and what to do about it, NULL when that is not known. `address` is as the user is told it,
 * NULL for one that declares no port; `asked_address` is the one the application is given, which has the session's
 * secret in it where the front door asks for one, NULL when that cannot be read; `authorization` is what a request
 * carries in its header instead, NULL for none. `config` and `access` are what the plugin that is the front door says of
 * its settings, in the version the session runs, as runtime/config.h takes both of a plugin; each NULL where it says
 * nothing of it, or where its files are damaged. Part of an answer, so it has no size.
 */
typedef struct runtime_layers_front_door {
    uint32_t is_missing;
    const char *why_missing;
    const char *address;
    const char *asked_address;
    const char *authorization;
    const spisor_value *config;
    const spisor_value *access;
} runtime_layers_front_door;

/**
 * An opening that was not refused: `is_stopped` is 1 when `asks_to_stop` ended it, `session` then NULL and `front_door`
 * empty. First shape ends at `storage`.
 */
typedef struct runtime_layers_open_answer {
    uint32_t size;
    uint32_t is_stopped;
    runtime_layers_session *session;
    runtime_layers_front_door front_door;
    void *storage;
} runtime_layers_open_answer;

typedef enum runtime_layers_standing {
    RUNTIME_LAYERS_SERVES,
    RUNTIME_LAYERS_AWAITED,
    RUNTIME_LAYERS_STAYS_AWAY,
    /** Enabled without being there, so nothing of what it offers is known. */
    RUNTIME_LAYERS_NOT_INSTALLED,
    /** Installed or enabled only after the session opened. */
    RUNTIME_LAYERS_INSTALLED_SINCE
} runtime_layers_standing;

/**
 * A plugin the user enabled for the loader, by `id`. `offers` are the capabilities and services its manifest provides,
 * in the version the session began with, or that is installed for one installed since. `is_known` is 0 and `offers`
 * empty for one that is not installed or whose files are damaged, and the program decides by the id. Part of an answer,
 * so it has no size.
 */
typedef struct runtime_layers_plugin {
    const char *id;
    /** A `runtime_layers_standing`. */
    uint32_t standing;
    uint32_t is_known;
    const char *const *offers;
    size_t offer_count;
} runtime_layers_plugin;

/**
 * A layer that serves now, by the `language` of its plugins. `run` is raised whenever the layer started anew or has
 * another address since the last look, and is comparable only within one session. Part of an answer, so it has no size.
 */
typedef struct runtime_layers_layer {
    const char *language;
    uint32_t run;
} runtime_layers_layer;

/** How the session stands now. First shape ends at `storage`. */
typedef struct runtime_layers_look_answer {
    uint32_t size;
    const runtime_layers_layer *layers;
    size_t layer_count;
    const runtime_layers_plugin *plugins;
    size_t plugin_count;
    void *storage;
} runtime_layers_look_answer;

/**
 * An environment. `kept` are the names of the variables `users_environment` left as the launch around this one did, since
 * that noted them as secrets and not what they were: the user is to be told of those the program does not set itself.
 * SPISOR_LAUNCH among them says that the note of the launch around cannot be read, so that every variable stays as it is,
 * which the user is to be told once. `variables` then has SPISOR_LAUNCH, by which `add_note` notes these as secrets
 * again, unnamed by the program, or all where nothing could be read: it stays in what is handed there.
 * `add_note` answers none. First shape ends at `storage`.
 */
typedef struct runtime_layers_environment_answer {
    uint32_t size;
    const runtime_variable *variables;
    size_t variable_count;
    const char *const *kept;
    size_t kept_count;
    void *storage;
} runtime_layers_environment_answer;

/**
 * The environment the application gets, `given`, and the user's own it was made from, `users`, of the launch of
 * `loader`. `secrets` names the variables of either that may hold a secret, as a key, a login or an address or header with
 * one in it, whether or not they differ. First shape ends at `secret_count`.
 */
typedef struct runtime_layers_note_argument {
    uint32_t size;
    const char *loader;
    const runtime_variable *given;
    size_t given_count;
    const runtime_variable *users;
    size_t users_count;
    const char *const *secrets;
    size_t secret_count;
} runtime_layers_note_argument;

/**
 * runtime's layers, answered by `runtime_layers_definition_of`. Every operation takes `context` first. One that is
 * REFUSED fills the refusal, freed by `release_refusal`. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_layers_definition {
    uint32_t size;
    void *context;
    /**
     * Forms the session or joins the one other launches of the loader hold, and waits until its front door serves or is
     * known to be missing, as `front_door` then says, or `asks_to_stop` ends the wait. No more is promised: any other
     * plugin may still be awaited or missing then, and may come or go later, and `look` tells how each stands. After a stop
     * or a refusal this process holds no layer, and of those it started none is left but for two: one another launch
     * holds stays, and one that still saves when a wait for LEAVING is stopped too ends within its own time. Refused
     * for a second session of the process, and for a `version` that is not the one in use, when nothing is switched and
     * the user is to start the program again.
     *
     * @blocking
     * @param caller Required, with both operations.
     */
    spisor_status (*open)(void *context, const runtime_layers_open_argument *argument,
                          const runtime_layers_caller *caller, runtime_layers_open_answer *answer,
                          spisor_refusal *refusal);
    /**
     * Has every layer of the session last as long as `process` too, however this one ends. What cannot be held is said,
     * and the watch tries it again. A process it was held for before is let go of, and another that is given its id once it
     * ended holds nothing. Refused for a process that does not run any more and for this one, which holds the session as
     * long as it is open.
     *
     * @blocking
     */
    spisor_status (*hold_for)(void *context, runtime_layers_session *session, int64_t process, spisor_refusal *refusal);
    /**
     * How the session stands, read at once: it waits for no layer and for no repair. What the loader's settings enable
     * is read anew, and nothing of it is told while they cannot be read. Refused for a session closed already.
     */
    spisor_status (*look)(void *context, runtime_layers_session *session, runtime_layers_look_answer *answer,
                          spisor_refusal *refusal);
    /**
     * Ends the watch, waiting for a repair under way, gives every hold of the session back and waits for each layer
     * nobody else holds to leave, until `asks_to_stop` ends that wait. A hold that is refused is said, and lasts as long as
     * the process it is for. OUT_OF_MEMORY when memory ran out for one: the session is then still open, though watched no
     * more, and is to be closed again. Nothing for a session closed already.
     *
     * @blocking
     */
    spisor_status (*close)(void *context, runtime_layers_session *session, spisor_refusal *refusal);
    /**
     * The user's own environment: `given` with each variable that a launch around this one changed as it was before
     * that, unless it was changed again since, and but for those in `kept`. Like `add_note` it takes no session, reads no
     * file and starts nothing; `loader`, `users` and `secrets` are not read.
     */
    spisor_status (*users_environment)(void *context, const runtime_layers_note_argument *argument,
                                       runtime_layers_environment_answer *answer, spisor_refusal *refusal);
    /**
     * `given` with a note of what differs in it from `users`, which `users_environment` goes by: the loader and each such
     * variable with BOTH ITS VALUES IN CLEAR, so also what the program emptied or took out of it, readable for every
     * program started inside the application. Of a variable `secrets` names the name alone is noted, neither value, and
     * so of one that was in `kept`, but only while the SPISOR_LAUNCH that `users_environment` answered is in `users` or
     * `given`: a program that takes it out of both names those itself. Nothing tells another secret by itself: one that
     * is not named is noted in clear.
     */
    spisor_status (*add_note)(void *context, const runtime_layers_note_argument *argument,
                              runtime_layers_environment_answer *answer, spisor_refusal *refusal);
    /**
     * Frees the session, which is closed before. As a release never waits, one that is still open stays so, with its
     * layers, until this process ends, and so does one released from inside `say` or `asks_to_stop`.
     */
    void (*release_session)(void *context, runtime_layers_session *session);
    void (*release_open_answer)(void *context, runtime_layers_open_answer *answer);
    void (*release_look_answer)(void *context, runtime_layers_look_answer *answer);
    void (*release_environment_answer)(void *context, runtime_layers_environment_answer *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_layers_definition;

/** The static runtime_layers_definition, living until the library is unloaded. */
RUNTIME_DEFINITION_API const void *runtime_layers_definition_of(void);

#ifdef __cplusplus
}
#endif

#endif
