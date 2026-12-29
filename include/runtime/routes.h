#ifndef RUNTIME_PUBLIC_ROUTES_H
#define RUNTIME_PUBLIC_ROUTES_H

/**
 * @file
 * runtime's `spisor.routes`: the one route deciding which way every plugin's `spisor.http.2` request leaves, directly or through a
 * proxy. A scope answers it under the id RUNTIME_ROUTES_SERVICE, beside `spisor.http.2`, only to a plugin whose access holds a
 * `network` entry of mode `route` with the target `any`. No library declares it and no function answers it: a scope
 * makes one for each such plugin, described by runtime's description of runtime_routes.
 *
 * One route serves the whole process. `http` asks it for every request naming no proxy of its own, but for one to
 * this machine or in clear to the private network, which goes straight there, with the requesting plugin's id, the
 * destination's origin and the request's route key, and goes the way it chooses: a proxy it chooses must be one the
 * route plugin's own `network` access entries of mode `proxy` name, and a route that refuses, fails or chooses
 * another refuses the request, naming the route plugin, so a request meant to leave through a proxy never goes
 * directly. `http` then tells the route what became of the request. The route plugin's own requests are never routed:
 * they leave as if no route were registered, checked against its own access as every plugin's are.
 *
 * Every call into the route counts as a call on the route plugin's scope, so that scope's release waits for every one
 * already running, and ends the route. A route is held until `unregister_route` or that release: the registration
 * keeps the scope alive until then, as every answer does.
 *
 * A size-prefixed struct is read only up to its `size`. Text the caller hands in is NUL-terminated UTF-8 borrowed for
 * the call; what an answer or a refusal points at is the provider's until the release for its kind. Every operation
 * may be called from any thread, the route's own from any thread `http` runs on.
 */

#include <stddef.h>
#include <stdint.h>

#include "spisor/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The id a scope answers runtime_routes under. */
#define RUNTIME_ROUTES_SERVICE "spisor.routes"

/**
 * What became of a routed request: SUCCEEDED once its response's head arrived, FAILED once its transfer failed on the
 * network or at its proxy before that, LIMITED once the requesting plugin judged its response limited by the address
 * it came from. Append-only: a published value keeps its number. A route that does not know an outcome learns nothing
 * from it and answers OK, so a new outcome needs no change of the contract.
 */
typedef enum runtime_route_outcome_kind {
    RUNTIME_ROUTE_SUCCEEDED = 1,
    RUNTIME_ROUTE_FAILED = 2,
    RUNTIME_ROUTE_LIMITED = 3
} runtime_route_outcome_kind;

/**
 * What `choose` is asked: `plugin`, the id of the plugin sending the request; `origin`, its destination's origin as
 * `scheme://host:port`, never its path or query; and `route_key`, the opaque text the request named for its route, such
 * as an account id, NULL for none. First shape ends at `route_key`.
 */
typedef struct runtime_route_question {
    uint32_t size;
    const char *plugin;
    const char *origin;
    const char *route_key;
} runtime_route_question;

/**
 * The way `choose` answers: `proxy` NULL to send the request directly, else the `http://host:port` it is tunnelled
 * through, with `proxy_user` and `proxy_password` sent to it as Basic credentials when both are given; `storage` is the
 * route's, freed by `release_choice`. First shape ends at `storage`.
 */
typedef struct runtime_route_choice {
    uint32_t size;
    const char *proxy;
    const char *proxy_user;
    const char *proxy_password;
    void *storage;
} runtime_route_choice;

/**
 * What became of one routed request: `plugin`, `origin` and `route_key` as its question carried them; `proxy`, the
 * proxy it was sent through, NULL when it went directly; `kind`, a runtime_route_outcome_kind; and
 * `latency_milliseconds`, the time from sending it until its head arrived when it SUCCEEDED, else 0. Members are only
 * ever appended. First shape ends at `latency_milliseconds`.
 */
typedef struct runtime_route_outcome {
    uint32_t size;
    const char *plugin;
    const char *origin;
    const char *route_key;
    const char *proxy;
    uint32_t kind;
    uint64_t latency_milliseconds;
} runtime_route_outcome;

/**
 * The route a plugin registers. Every argument `http` hands it is valid for the call alone. First shape ends at
 * `release_refusal`.
 */
typedef struct runtime_route {
    uint32_t size;
    void *context;
    /**
     * Chooses which way a request leaves. @blocking a route may ask elsewhere before it answers.
     *
     * @return OK with the choice filled; any other answer refuses the request, naming the route plugin.
     */
    spisor_status (*choose)(void *context, const runtime_route_question *question, runtime_route_choice *choice,
                            spisor_refusal *refusal);
    /**
     * Hears what became of a request it chose a way for, on the thread whose `open` sent it: SUCCEEDED once when its
     * response's head arrived, or FAILED once when its transfer failed on the network or at its proxy before that. A
     * request cancelled, ended by its scope's release, stopped at a redirect its plugin's access does not name, or
     * that ran out of memory before its head is heard of not at all, and neither is one whose certificate the system
     * refused: the server or its url may be at fault as well as a proxy that opens TLS itself, so a route that keeps a
     * list of proxies cannot tell from here that one of them does. LIMITED is heard once for each report of the
     * requesting plugin, through `http`'s `limited`. Nothing is heard once the route ended.
     *
     * @return any answer; it is not read.
     */
    spisor_status (*hear)(void *context, const runtime_route_outcome *outcome);
    void (*release_choice)(void *context, runtime_route_choice *choice);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_route;

/**
 * What `register_route` registers: `route`, the plugin's route, valid until `unregister_route` returned or the
 * plugin's scope was released. First shape ends at `route`.
 */
typedef struct runtime_route_registration {
    uint32_t size;
    const runtime_route *route;
} runtime_route_registration;

/**
 * One route plugin's routes. The refusal may be NULL for none. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct runtime_routes {
    uint32_t size;
    void *context;
    /**
     * Registers the plugin's route, the one route of the process.
     *
     * @return OK; MALFORMED for a registration or a route short of its first shape, or a route missing an operation;
     * REFUSED, naming the plugin holding it, while a route is registered, this plugin's own included, for a plugin
     * whose access holds no `network` entry of mode `route` with the target `any`, and once the scope's release began;
     * OUT_OF_MEMORY.
     */
    spisor_status (*register_route)(void *context, const runtime_route_registration *registration,
                                    spisor_refusal *refusal);
    /**
     * Ends the plugin's route, waiting until every call into it already running returned, so its context may be freed
     * once this returns.
     *
     * @return OK; NONE when the plugin holds no route; REFUSED, ending nothing, when called on a thread inside the
     * route's own `choose` or `hear`, which it would wait for; REFUSED once the scope's release began, which ends it as
     * well.
     */
    spisor_status (*unregister_route)(void *context, spisor_refusal *refusal);
    void (*release_refusal)(void *context, spisor_refusal *refusal);
} runtime_routes;

#ifdef __cplusplus
}
#endif

#endif
