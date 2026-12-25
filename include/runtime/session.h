#ifndef RUNTIME_PUBLIC_SESSION_H
#define RUNTIME_PUBLIC_SESSION_H

/**
 * @file
 * runtime's `spisor.session`: what a plugin may know of the others its session was to run, answered in each plugin's scope under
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
#define RUNTIME_SESSION_SERVICE "spisor.session"

/**
 * How a plugin of the session stands. Append-only: a published value keeps its number. A reader that does not know a
 * state goes by the flags beside it and shows its `reason`, so a new state needs no change of the contract.
 */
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
    RUNTIME_SESSION_ENABLED_SINCE = 9,
    /** It runs, but the user switched it off since the session began: nothing new is to be asked of it. */
    RUNTIME_SESSION_SWITCHED_OFF = 10
} runtime_session_state;

/**
 * One plugin: its `id`, its `state`, and what a caller that needs no more reads of it:
 * `is_serving`, `is_awaited`, 1 for one that may come without anybody doing something, `is_next_session`, 1 for one
 * enabled since, `is_switched_off`, 1 for one that runs and is to be asked nothing new. `reason` is one line for the user's screen, in the words the window was told where it was told any. It
 * may hold paths and a plugin's own words, so it is sent to nobody else.
 */
typedef struct runtime_session_plugin {
    const char *id;
    /** A runtime_session_state. */
    uint32_t state;
    uint32_t is_serving;
    uint32_t is_awaited;
    uint32_t is_next_session;
    uint32_t is_switched_off;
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

/**
 * The `ids` of the plugins the loader's settings do not enable now, whatever became of them: those the settings name, and
 * those of the session they name no more, each once. `unread` says why the settings cannot be read, for the user's screen, the ids then being what they last said, and is NULL when
 * they can. First shape ends at `storage`.
 */
typedef struct runtime_session_switched_off {
    uint32_t size;
    const char *const *ids;
    size_t id_count;
    const char *unread;
    void *storage;
} runtime_session_switched_off;

/** The key of one of the asking plugin's own settings, such as `routing.modelMap`. First shape ends at `key`. */
typedef struct runtime_session_setting_question {
    uint32_t size;
    const char *key;
} runtime_session_setting_question;

/**
 * The setting as JSON text, its default included, NULL for one that has no value. `unread` says why it cannot be told and
 * what to do about it, for the user's screen, `json` then being NULL and what the plugin was told last still to hold, and is
 * NULL when it can. First
 * shape ends at `is_lost`.
 */
typedef struct runtime_session_setting {
    uint32_t size;
    const char *json;
    const char *unread;
    void *storage;
    /** 1 when `unread` tells that a setting declared `remembered` is lost, for a plugin with words of its own for it. */
    uint32_t is_lost;
} runtime_session_setting;

/**
 * The secret, 64 hexadecimal digits, and the last few of the sessions `earlier`, the latest first, which let nobody in and only
 * tell a window left over from another program. First shape ends at `earlier_count`.
 */
typedef struct runtime_session_entry {
    uint32_t size;
    const char *secret;
    void *storage;
    const char *const *earlier;
    size_t earlier_count;
} runtime_session_entry;

/**
 * What one plugin may ask of its session. The refusal may be NULL for none. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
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
    /**
     * Which plugins the user switched off, for a consumer to ask before each thing it asks of one: a plugin may serve on
     * after that, since the session keeps its process. @blocking it reads the loader's settings and nothing else.
     *
     * @return OK; MALFORMED for an answer that is not empty; REFUSED outside a session, as in an action's run, and once the
     * scope was released; OUT_OF_MEMORY.
     */
    spisor_status (*switched_off)(void *context, runtime_session_switched_off *answer, spisor_refusal *refusal);
    void (*release_switched_off)(void *context, runtime_session_switched_off *answer);
    /**
     * One setting as it stands at the call, for a plugin that takes a change while windows are open. It differs from
     * `weivel.config` in one thing: that reads a settings file that is cut short, as while an editor writes it, or gone as if
     * it said nothing, which would undo the user's choice. Here a file that cannot be read, and one that was there at an
     * earlier call of this scope and is no more, leaves the setting `unread`. So does the loss of a setting declared
     * `remembered` (runtime/config.h), for it and for one that holds it. A declared secret has no value here.
     * @blocking it reads the plugin's settings files.
     *
     * @return OK; MALFORMED for a question without a key or an answer that is not empty; REFUSED once the scope was
     * released; OUT_OF_MEMORY.
     */
    spisor_status (*setting)(void *context, const runtime_session_setting_question *argument,
                             runtime_session_setting *answer, spisor_refusal *refusal);
    void (*release_setting)(void *context, runtime_session_setting *answer);
    /**
     * What the windows of the session put before every path they ask the front door for: `/<secret>/v1/...`. Only the
     * loader's front door is told, and only when its manifest says `"frontDoor": {"entry": "path"}`, upon which a launch hands
     * its application the address with it. A front door asks for it before every request, since one session may follow on
     * another while it runs, refuses every request without it, and opens to nobody when it is refused the secret itself. It
     * keeps the secret out of every log, error text and request it sends on.
     * @blocking it reads the file the session keeps it in, which only the user may read.
     *
     * @return OK; MALFORMED for an answer that is not empty; REFUSED for any other plugin, outside a session, when it
     * cannot be drawn or kept, and once the scope was released; OUT_OF_MEMORY.
     */
    spisor_status (*entry)(void *context, runtime_session_entry *answer, spisor_refusal *refusal);
    void (*release_entry)(void *context, runtime_session_entry *answer);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_session;

#ifdef __cplusplus
}
#endif

#endif
