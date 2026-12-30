#ifndef RUNTIME_PLUGIN_SCOPE_H
#define RUNTIME_PLUGIN_SCOPE_H

#include <weivel/scope.h>
#include <weivel/services.h>

#include "config.h"
#include "runtime/http.h"
#include "runtime/routes.h"
#include "runtime/secrets.h"
#include "runtime/session.h"
#include "scope_host.h"
#include "scope_manifest.h"
#include "spisor/status.h"
#include "thread.h"

/** The plugin's directories its `paths` answers, each absolute and resolved once at the open. */
typedef struct runtime_scope_directories {
    char *cache;
    char *config;
    char *plugin;
} runtime_scope_directories;

/**
 * The bodies of a scope's `http` that hold one of its places, from `first` on, `count` of them: each until it was
 * released and its transfer is over. `ending` of them are released and their transfer is not over yet, and `running`
 * transfers have a thread at work. `finished` is the last whose thread said so and is still to be joined. `changed`
 * wakes whoever waits for a transfer to be over. `ended` is set once the scope's release began, after which no response
 * opens.
 */
typedef struct runtime_scope_bodies {
    spisor_mutex lock;
    runtime_condition changed;
    runtime_http_body *first;
    runtime_http_body *finished;
    size_t count;
    size_t ending;
    size_t running;
    int ended;
} runtime_scope_bodies;

/**
 * The calls running on a scope, `running` of them, which its release waits for, `ended` once the release began, after
 * which no call enters. `idle` wakes the release when the last call leaves.
 */
typedef struct runtime_scope_calls {
    spisor_mutex lock;
    runtime_condition idle;
    size_t running;
    int ended;
} runtime_scope_calls;

/**
 * One plugin's scope, which the scope's `storage` holds: the definitions it answers, each with this scope as its
 * `context`, the further services `services` lists, `service_count` of them (its `http`, its `session`, and its
 * `routes` when the plugin's access grants routes), and what they read. Nothing in it but `references`, `bodies` and
 * `calls`, which their locks guard, and `opened_before`, which open_scopes.h keeps, changes after the open, so every
 * operation reads it from any thread.
 *
 * Every operation of every definition here, but a release, enters the scope first and leaves it when done, and the
 * scope's release (runtime_plugin_scope_close) waits until every call that entered has left before it frees anything. A
 * call already running when the release begins is waited for; starting one after it began is the caller's misuse, as
 * with every service, and answers REFUSED while the scope's memory still lives.
 *
 * @implNote Every answer and refusal an operation here fills with storage, an open `http` response and a cancel
 * included, holds a reference, and its release, given the definition's context, drops it; so the scope, its definitions
 * included, lives until the last one is released, however soon the scope is released, and a release read through a
 * definition after the scope's release still finds it. A log entry waiting for the writer holds one too. The scope's
 * release still ends every transfer and waits for every running call; it does not wait for answers. A refusal saying
 * the scope was released holds no storage and no reference.
 */
typedef struct runtime_plugin_scope {
    weivel_standard_config config;
    weivel_standard_secrets secrets;
    weivel_standard_paths paths;
    weivel_standard_log log;
    runtime_http http;
    runtime_routes routes;
    runtime_session session;
    /** The settings files `session`'s `setting` saw last (runtime_config_sure_value), under a lock of that file's. */
    int settings_seen;
    weivel_standard_scope_service services[3];
    size_t service_count;
    runtime_scope_bodies bodies;
    runtime_scope_calls calls;
    runtime_owned_scope_host host;
    runtime_scope_manifest manifest;
    runtime_scope_directories directories;
    volatile long references;
    struct runtime_plugin_scope *opened_before;
} runtime_plugin_scope;

/**
 * Opens the scope of the plugin whose manifest is at `manifest_path`, in the started host, into `*scope`, holding one
 * reference.
 *
 * @return OK; REFUSED when no host is started, the manifest is refused (runtime_read_scope_manifest), or its config
 * name or id is no portable path segment; OUT_OF_MEMORY. `*scope` is NULL unless the answer is OK.
 */
spisor_status runtime_plugin_scope_open(const char *manifest_path, runtime_plugin_scope **scope,
                                        spisor_refusal *refusal);

/**
 * Counts a call into the scope, from any thread. @return OK; REFUSED, saying the plugin's scope was released, once its
 * release began, the call counted nowhere.
 */
spisor_status runtime_plugin_scope_enter(runtime_plugin_scope *scope, spisor_refusal *refusal);

/**
 * runtime_plugin_scope_enter for an operation answering through `weivel/services.h`: OK, the call counted in; MALFORMED
 * for an unusable refusal; or REFUSED with the refusal filled as runtime_answer_service fills one.
 */
weivel_status runtime_plugin_scope_enter_service(runtime_plugin_scope *scope, weivel_standard_service_refusal *refusal);

/** A refusal's storage when the refusal reaches its first shape, else NULL. */
void *runtime_refusal_storage(const spisor_refusal *refusal);

/**
 * Holds the scope once for an answer an operation filled with storage (`answer_storage`, NULL for none) and once for
 * a refusal it filled, so the scope, its definitions included, lives until each is released.
 */
void runtime_plugin_scope_hold_answers(runtime_plugin_scope *scope, const void *answer_storage,
                                       const weivel_standard_service_refusal *refusal);

/** runtime_plugin_scope_hold_answers for a spisor_refusal, whose storage before the call was `refusal_before`. */
void runtime_plugin_scope_hold_spisor_answers(runtime_plugin_scope *scope, const void *answer_storage,
                                              const void *refusal_before, const spisor_refusal *refusal);

/** Drops the reference an answer held, when `storage`, the storage it had before its release, was set. */
void runtime_plugin_scope_drop_answer(void *context, const void *storage);

/** The scope definitions' release of a refusal they filled, dropping the reference it held. */
void runtime_plugin_scope_release_refusal(void *context, weivel_standard_service_refusal *refusal);
void runtime_plugin_scope_release_spisor_refusal(void *context, spisor_refusal *refusal);

/** Counts a call out of the scope that entered it, waking the release when it was the last. */
void runtime_plugin_scope_leave(runtime_plugin_scope *scope);

/**
 * Begins the scope's release: from now no call enters, every `http` transfer is ended so a call waiting on one returns,
 * and then it waits, without polling, until every call that entered has left, a call into the route the plugin
 * registered included, and ends that route. NULL does nothing.
 */
void runtime_plugin_scope_close(runtime_plugin_scope *scope);

/** Takes one more reference to an open scope, from any thread. */
void runtime_plugin_scope_hold(runtime_plugin_scope *scope);

/** Drops one reference, freeing the scope and everything it holds with the last; NULL is accepted and does nothing. */
void runtime_plugin_scope_release(runtime_plugin_scope *scope);

/**
 * The config request every operation of the scope starts from, pointing into the scope. It names no secret places,
 * so runtime's config answers a declared secret NONE and never reads one: secrets reach a plugin only through
 * `weivel.secrets`.
 */
runtime_config_request runtime_plugin_scope_request(const runtime_plugin_scope *scope);

/** The secret places of the host the scope opened in. */
runtime_secret_places runtime_plugin_scope_secret_places(const runtime_plugin_scope *scope);

/** The scope's `config`, served over runtime's config service. */
void runtime_scope_config_fill(runtime_plugin_scope *scope);

/** The scope's `secrets`, served over runtime's secrets service for the plugin's id alone. */
void runtime_scope_secrets_fill(runtime_plugin_scope *scope);

/**
 * Resolves the scope's directories, each the plugin's own. @return OK; REFUSED when the plugin's id is no portable
 * path segment, so no folder can carry it; OUT_OF_MEMORY. None is resolved unless the answer is OK.
 */
spisor_status runtime_scope_paths_resolve(runtime_plugin_scope *scope, spisor_refusal *refusal);

/** Frees the directories and leaves them empty. */
void runtime_scope_directories_free(runtime_scope_directories *directories);

/** The scope's `paths`, answering the directories runtime_scope_paths_resolve resolved. */
void runtime_scope_paths_fill(runtime_plugin_scope *scope);

/** The scope's `log`, handing each entry to the log's writer (log_writer.h). */
void runtime_scope_log_fill(runtime_plugin_scope *scope);

/** The scope's `http` (runtime/http.h), listed as its first further service under RUNTIME_HTTP_SERVICE. */
void runtime_scope_http_fill(runtime_plugin_scope *scope);

/** Ends every response of the scope's `http` still open, waiting until each stopped; NULL does nothing. */
void runtime_scope_http_end(runtime_plugin_scope *scope);

/** The scope's `session` (runtime/session.h), listed under RUNTIME_SESSION_SERVICE. */
void runtime_scope_session_fill(runtime_plugin_scope *scope);

#endif
