#include "scope_routes.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "download/origin.h"
#include "http_access.h"
#include "own_contracts.h"
#include "runtime/routes.h"
#include "scope_test_hooks.h"
#include "spisor/definition.h"
#include "standard_refusal.h"
#include "thread.h"

#define ROUTE_SHAPE SPISOR_SHAPE_THROUGH(runtime_route, release_refusal)
#define REGISTRATION_SHAPE SPISOR_SHAPE_THROUGH(runtime_route_registration, route)
#define ROUTE_FIX "check the route plugin %s, or disable it so requests leave directly, then send the request again"
#define PROXY_FIX                                                                                             \
    "declare the proxy in %s's plugin.json under access, as {\"kind\": \"network\", \"mode\": \"proxy\", " \
    "\"target\": \"setting:<key>\"} with that setting holding it, or have the route choose a proxy it declares"
#define GRANT_FIX                                                                                  \
    "declare {\"kind\": \"network\", \"mode\": \"route\", \"target\": \"any\"} under access in %s's " \
    "plugin.json, then open its scope again"
#define HELD_FIX "unregister the route of %s, or disable that plugin, so one route serves the process"

/**
 * One registration of a route: the definition copied, and its owner's scope, which the registration holds until it
 * ends. `calls` counts the calls into the route still running, which its end waits for, `ended` once it began; the
 * holder itself lives while `references` holds it, the registration's own and one per way it chose. The routes' lock
 * guards every member that changes.
 */
struct runtime_route_holder {
    runtime_route route;
    runtime_plugin_scope *owner;
    char *owner_id;
    size_t calls;
    int ended;
    size_t references;
};

/**
 * How many calls into a route the current thread is inside, so an unregister from inside one is refused rather than
 * waiting for itself.
 */
static _Thread_local unsigned route_calls_on_this_thread;

/** The one route of the process, NULL for none; `idle` wakes an end waiting for the calls into a route to return. */
static struct {
    spisor_mutex lock;
    runtime_condition idle;
    runtime_route_holder *current;
} routes = {SPISOR_MUTEX_INIT, RUNTIME_CONDITION_INIT, NULL};

static void drop_holder(runtime_route_holder *holder) {
    size_t left;
    spisor_mutex_lock(&routes.lock);
    left = --holder->references;
    spisor_mutex_unlock(&routes.lock);
    if (left == 0) {
        spisor_memory_release(holder->owner_id);
        spisor_memory_release(holder);
    }
}

/** Counts a call into the current route, holding it; NULL when none is registered. */
static runtime_route_holder *call_current(void) {
    runtime_route_holder *holder;
    spisor_mutex_lock(&routes.lock);
    holder = routes.current;
    if (holder != NULL) {
        holder->references++;
        holder->calls++;
    }
    spisor_mutex_unlock(&routes.lock);
    return holder;
}

/** Counts a call into `holder` unless its route ended; whether it did. */
static int call_holder(runtime_route_holder *holder) {
    int counted;
    spisor_mutex_lock(&routes.lock);
    counted = !holder->ended;
    if (counted) {
        holder->calls++;
    }
    spisor_mutex_unlock(&routes.lock);
    return counted;
}

static void end_call(runtime_route_holder *holder) {
    spisor_mutex_lock(&routes.lock);
    if (--holder->calls == 0) {
        runtime_condition_wake_all(&routes.idle);
    }
    spisor_mutex_unlock(&routes.lock);
}

/**
 * Fills the refusal with the detail `format` words and the fix `fix_format` words of `plugin`, answering REFUSED or
 * OUT_OF_MEMORY.
 */
static spisor_status refuse_formatted(spisor_refusal *refusal, const char *fix_format, const char *plugin,
                                      const char *format, ...) {
    va_list arguments;
    va_list measuring;
    int length;
    char *detail;
    char *fix;
    spisor_status status = SPISOR_OUT_OF_MEMORY;
    va_start(arguments, format);
    va_copy(measuring, arguments);
    length = vsnprintf(NULL, 0, format, measuring);
    va_end(measuring);
    detail = length < 0 ? NULL : spisor_memory_allocate((size_t)length + 1);
    if (detail != NULL) {
        vsnprintf(detail, (size_t)length + 1, format, arguments);
    }
    va_end(arguments);
    fix = spisor_memory_allocate(strlen(fix_format) + strlen(plugin) + 1);
    if (detail != NULL && fix != NULL) {
        snprintf(fix, strlen(fix_format) + strlen(plugin) + 1, fix_format, plugin);
        status = spisor_refuse_as(refusal, SPISOR_REFUSED, detail, fix);
    }
    spisor_memory_release(detail);
    spisor_memory_release(fix);
    return status;
}

static char *copy_text(const char *text) {
    return text == NULL ? NULL : spisor_memory_duplicate_text(text);
}

static int copied(const char *source, const char *copy) {
    return source == NULL || copy != NULL;
}

static void free_secret(char *text) {
    if (text != NULL) {
        spisor_overwrite(text, strlen(text));
    }
    spisor_memory_release(text);
}

/** Whether a choice the route answered can be sent: a proxy text or none, and credentials only both and with one. */
static int is_usable_choice(const runtime_route_choice *choice) {
    int has_user = choice->proxy_user != NULL;
    int has_password = choice->proxy_password != NULL;
    if (!spisor_has_shape(choice->size, SPISOR_SHAPE_THROUGH(runtime_route_choice, storage))) {
        return 0;
    }
    if (choice->proxy == NULL) {
        return !has_user && !has_password;
    }
    return choice->proxy[0] != '\0' && has_user == has_password;
}

/** Copies the choice's proxy and credentials into the way; 0 when memory ran out. */
static int copy_choice(const runtime_route_choice *choice, runtime_route_way *way) {
    way->proxy = copy_text(choice->proxy);
    way->proxy_user = copy_text(choice->proxy_user);
    way->proxy_password = copy_text(choice->proxy_password);
    return copied(choice->proxy, way->proxy) && copied(choice->proxy_user, way->proxy_user) &&
           copied(choice->proxy_password, way->proxy_password);
}

/** The origin of `url` as `scheme://host:port`, or a phrase saying it has none, so a refusal never names a path. */
static void origin_of(const char *url, char *origin, size_t capacity) {
    if (!download_origin_text(url, origin, capacity)) {
        snprintf(origin, capacity, "a url whose origin cannot be read");
    }
}

/**
 * Refuses a proxy the route plugin's access does not name, without naming the proxy: the refusal reaches the requesting
 * plugin, which is not to learn the route plugin's proxies.
 */
static spisor_status refuse_proxy(const runtime_route_holder *holder, const runtime_route_way *way,
                                  spisor_refusal *refusal) {
    return refuse_formatted(refusal, PROXY_FIX, holder->owner_id,
                            "the route of %s answered %s's request to %s with a proxy no network access of mode proxy "
                            "in %s's plugin.json names",
                            holder->owner_id, way->plugin, way->origin, holder->owner_id);
}

/**
 * Asks the route, inside its owner's scope, and copies what it chose into `way`, releasing the choice before the proxy
 * is checked against the owner's access, so nothing the route changes afterwards is read. The choice and the refusal
 * are both released whatever the route answered, since a route may fill either beside the other.
 */
static spisor_status ask_route(const runtime_route_holder *holder, runtime_route_way *way, spisor_refusal *refusal) {
    runtime_route_question question = SPISOR_INIT(runtime_route_question);
    runtime_route_choice choice = SPISOR_INIT(runtime_route_choice);
    spisor_refusal refused = SPISOR_INIT(spisor_refusal);
    const runtime_route *route = &holder->route;
    spisor_status status;
    int usable;
    int whole;
    int allowed = 0;
    question.plugin = way->plugin;
    question.origin = way->origin;
    question.route_key = way->route_key;
    route_calls_on_this_thread++;
    status = route->choose(route->context, &question, &choice, &refused);
    route_calls_on_this_thread--;
    usable = status == SPISOR_OK && is_usable_choice(&choice);
    whole = !usable || copy_choice(&choice, way);
    route->release_choice(route->context, &choice);
    route->release_refusal(route->context, &refused);
    if (status != SPISOR_OK) {
        return refuse_formatted(refusal, ROUTE_FIX, holder->owner_id,
                                "the route of %s refused to choose a way for %s's request to %s", holder->owner_id,
                                way->plugin, way->origin);
    }
    if (!whole) {
        return SPISOR_OUT_OF_MEMORY;
    }
    if (!usable) {
        return refuse_formatted(refusal, ROUTE_FIX, holder->owner_id,
                                "the route of %s answered %s's request to %s with a choice that cannot be sent",
                                holder->owner_id, way->plugin, way->origin);
    }
    if (way->proxy == NULL) {
        return SPISOR_OK;
    }
    status = runtime_http_may_route_through(holder->owner, way->proxy, &allowed);
    if (status != SPISOR_OK || allowed) {
        return status;
    }
    return refuse_proxy(holder, way, refusal);
}

/** Asks the route as a call on its owner's scope, refusing when that scope's release already began. */
static spisor_status ask_in_owner(const runtime_route_holder *holder, runtime_route_way *way, spisor_refusal *refusal) {
    spisor_status status;
    if (runtime_plugin_scope_enter(holder->owner, NULL) != SPISOR_OK) {
        return refuse_formatted(refusal, ROUTE_FIX, holder->owner_id,
                                "the route of %s ended while it was asked a way for %s's request to %s",
                                holder->owner_id, way->plugin, way->origin);
    }
    status = ask_route(holder, way, refusal);
    runtime_plugin_scope_leave(holder->owner);
    return status;
}

/** Copies the question's texts into `way`; 0 when memory ran out. */
static int copy_question(const runtime_plugin_scope *requester, const char *url, const char *route_key,
                         runtime_route_way *way) {
    char origin[DOWNLOAD_ORIGIN_TEXT_SIZE];
    origin_of(url, origin, sizeof origin);
    way->plugin = spisor_memory_duplicate_text(requester->manifest.id);
    way->origin = spisor_memory_duplicate_text(origin);
    way->route_key = copy_text(route_key);
    return way->plugin != NULL && way->origin != NULL && copied(route_key, way->route_key);
}

#if defined(RUNTIME_SCOPE_TEST_HOOKS)
static int every_url_is_routed;

void runtime_scope_test_route_every_url(int routed) {
    every_url_is_routed = routed;
}
#define IS_EVERY_URL_ROUTED every_url_is_routed
#else
#define IS_EVERY_URL_ROUTED 0
#endif

int runtime_routes_carry(const char *url) {
    return IS_EVERY_URL_ROUTED || (!download_is_loopback_url(url) && !download_travels_in_clear(url));
}

int runtime_routes_apply(const runtime_plugin_scope *requester) {
    int applies;
    spisor_mutex_lock(&routes.lock);
    applies = routes.current != NULL && routes.current->owner != requester;
    spisor_mutex_unlock(&routes.lock);
    return applies;
}

spisor_status runtime_routes_choose(const runtime_plugin_scope *requester, const char *url, const char *route_key,
                                    runtime_route_way *way, spisor_refusal *refusal) {
    runtime_route_holder *holder;
    spisor_status status;
    memset(way, 0, sizeof *way);
    holder = call_current();
    if (holder != NULL && holder->owner == requester) {
        end_call(holder);
        drop_holder(holder);
        holder = NULL;
    }
    if (holder == NULL) {
        return SPISOR_NONE;
    }
    way->route = holder;
    status = copy_question(requester, url, route_key, way) ? ask_in_owner(holder, way, refusal) : SPISOR_OUT_OF_MEMORY;
    end_call(holder);
    if (status != SPISOR_OK) {
        runtime_route_way_free(way);
    }
    return status;
}

void runtime_routes_hear(const runtime_route_way *way, uint32_t kind, uint64_t latency_milliseconds) {
    runtime_route_holder *holder = way->route;
    runtime_route_outcome outcome = SPISOR_INIT(runtime_route_outcome);
    if (holder == NULL || !call_holder(holder)) {
        return;
    }
    outcome.plugin = way->plugin;
    outcome.origin = way->origin;
    outcome.route_key = way->route_key;
    outcome.proxy = way->proxy;
    outcome.kind = kind;
    outcome.latency_milliseconds = latency_milliseconds;
    if (runtime_plugin_scope_enter(holder->owner, NULL) == SPISOR_OK) {
        route_calls_on_this_thread++;
        (void)holder->route.hear(holder->route.context, &outcome);
        route_calls_on_this_thread--;
        runtime_plugin_scope_leave(holder->owner);
    }
    end_call(holder);
}

void runtime_route_way_free(runtime_route_way *way) {
    if (way->route != NULL) {
        drop_holder(way->route);
    }
    spisor_memory_release(way->plugin);
    spisor_memory_release(way->origin);
    spisor_memory_release(way->route_key);
    spisor_memory_release(way->proxy);
    spisor_memory_release(way->proxy_user);
    free_secret(way->proxy_password);
    memset(way, 0, sizeof *way);
}

/** Takes the route `scope` registered out of the process and waits until no call into it runs; NULL when it has none. */
static runtime_route_holder *end_route_of(const runtime_plugin_scope *scope) {
    runtime_route_holder *holder;
    spisor_mutex_lock(&routes.lock);
    holder = routes.current;
    if (holder != NULL && holder->owner == scope) {
        routes.current = NULL;
        holder->ended = 1;
        while (holder->calls > 0) {
            runtime_condition_wait(&routes.idle, &routes.lock);
        }
    } else {
        holder = NULL;
    }
    spisor_mutex_unlock(&routes.lock);
    return holder;
}

/** Ends the route `scope` registered: its scope's hold given back and the registration's reference dropped. */
static int end_owned(runtime_plugin_scope *scope) {
    runtime_route_holder *holder = end_route_of(scope);
    if (holder == NULL) {
        return 0;
    }
    runtime_plugin_scope_release(holder->owner);
    drop_holder(holder);
    return 1;
}

void runtime_routes_end_owned_by(runtime_plugin_scope *scope) {
    (void)end_owned(scope);
}

static int is_usable_route(const runtime_route *route) {
    return route != NULL && spisor_has_shape(route->size, ROUTE_SHAPE) && route->choose != NULL &&
           route->hear != NULL && route->release_choice != NULL && route->release_refusal != NULL;
}

static spisor_status refuse_ungranted(const runtime_plugin_scope *scope, spisor_refusal *refusal) {
    return refuse_formatted(refusal, GRANT_FIX, scope->manifest.id,
                            "%s may not register a route: no network access of mode route with the target any in its "
                            "plugin.json grants it",
                            scope->manifest.id);
}

static spisor_status refuse_held(const char *holder_id, spisor_refusal *refusal) {
    return refuse_formatted(refusal, HELD_FIX, holder_id,
                            "a route is registered already, by %s, and the process takes one route at a time",
                            holder_id);
}

/** Makes `holder` the process's route, holding its owner's scope, unless one is registered, naming its plugin. */
static spisor_status install_route(runtime_route_holder *holder, spisor_refusal *refusal) {
    spisor_status status = SPISOR_OK;
    spisor_mutex_lock(&routes.lock);
    if (routes.current != NULL) {
        status = refuse_held(routes.current->owner_id, refusal);
    } else {
        routes.current = holder;
        runtime_plugin_scope_hold(holder->owner);
    }
    spisor_mutex_unlock(&routes.lock);
    return status;
}

static runtime_route_holder *new_holder(runtime_plugin_scope *scope, const runtime_route *route) {
    runtime_route_holder *holder = spisor_memory_allocate_zeroed(1, sizeof *holder);
    if (holder == NULL) {
        return NULL;
    }
    memcpy(&holder->route, route, sizeof holder->route);
    holder->route.size = (uint32_t)sizeof holder->route;
    holder->owner = scope;
    holder->references = 1;
    holder->owner_id = spisor_memory_duplicate_text(scope->manifest.id);
    if (holder->owner_id == NULL) {
        spisor_memory_release(holder);
        return NULL;
    }
    return holder;
}

static spisor_status register_route(runtime_plugin_scope *scope, const runtime_route_registration *registration,
                                    spisor_refusal *refusal) {
    runtime_route_holder *holder;
    spisor_status status;
    if (registration == NULL || !spisor_has_shape(registration->size, REGISTRATION_SHAPE) ||
        !is_usable_route(registration->route)) {
        return spisor_refuse_shape(refusal, "routes' register_route");
    }
    if (!runtime_http_may_route(scope)) {
        return refuse_ungranted(scope, refusal);
    }
    holder = new_holder(scope, registration->route);
    if (holder == NULL) {
        return SPISOR_OUT_OF_MEMORY;
    }
    status = install_route(holder, refusal);
    if (status != SPISOR_OK) {
        spisor_memory_release(holder->owner_id);
        spisor_memory_release(holder);
    }
    return status;
}

static spisor_status entered_register_route(void *context, const runtime_route_registration *registration,
                                            spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = register_route(context, registration, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

static spisor_status unregister_route(runtime_plugin_scope *scope, spisor_refusal *refusal) {
    if (route_calls_on_this_thread > 0) {
        return spisor_refuse_as(refusal, SPISOR_REFUSED,
                                "a route cannot end itself from inside its own choose or hear, which unregistering "
                                "would wait for",
                                "unregister the route after its call returned, from another call");
    }
    return end_owned(scope) ? SPISOR_OK : SPISOR_NONE;
}

static spisor_status entered_unregister_route(void *context, spisor_refusal *refusal) {
    spisor_status status = runtime_plugin_scope_enter(context, refusal);
    if (status == SPISOR_OK) {
        void *before = runtime_refusal_storage(refusal);
        status = unregister_route(context, refusal);
        runtime_plugin_scope_hold_spisor_answers(context, NULL, before, refusal);
        runtime_plugin_scope_leave(context);
    }
    return status;
}

void runtime_scope_routes_fill(runtime_plugin_scope *scope) {
    runtime_routes *definition = &scope->routes;
    definition->size = (uint32_t)sizeof *definition;
    definition->context = scope;
    definition->register_route = entered_register_route;
    definition->unregister_route = entered_unregister_route;
    definition->release_refusal = runtime_plugin_scope_release_spisor_refusal;
    if (runtime_http_may_route(scope)) {
        weivel_standard_scope_service *service = &scope->services[scope->service_count++];
        service->id = RUNTIME_ROUTES_SERVICE;
        service->definition = definition;
        service->description = runtime_own_description(RUNTIME_ROUTES_SERVICE);
    }
}
