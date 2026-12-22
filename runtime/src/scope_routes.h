#ifndef RUNTIME_SCOPE_ROUTES_H
#define RUNTIME_SCOPE_ROUTES_H

#include <stdint.h>

#include "plugin_scope.h"
#include "spisor/status.h"

typedef struct runtime_route_holder runtime_route_holder;

/**
 * The way the route chose for one request, every text copied from its choice: `route` the registration it came from,
 * held, NULL for a request no route chose a way for; `proxy` with its credentials NULL for a direct one.
 */
typedef struct runtime_route_way {
    runtime_route_holder *route;
    char *plugin;
    char *origin;
    char *route_key;
    char *proxy;
    char *proxy_user;
    char *proxy_password;
} runtime_route_way;

/**
 * Whether a request to `url` may be handed to a route: not one to this machine, whatever its scheme, which no proxy can
 * carry there, nor one in clear to the private network, which the user listed as going straight to its address.
 */
int runtime_routes_carry(const char *url);

/** Whether a route other than one of its own is registered now for a request of `requester`. */
int runtime_routes_apply(const runtime_plugin_scope *requester);

/**
 * Asks the route registered now which way a request of `requester` to `url` leaves, `route_key` copied first. The
 * call counts as one on the route plugin's scope; the choice's texts are copied and the choice released before its
 * proxy is checked against the route plugin's access of mode `proxy`.
 *
 * @implNote The route plugin's own requests are never routed: a `choose` or a `hear` sending one would otherwise ask
 * its own route again, without end.
 *
 * @return OK with `*way` filled; NONE, `*way` left empty, when no route is registered or `requester` is the route
 * plugin's own scope; REFUSED naming the route plugin
 * for a route that refused, failed, ended while it was asked, or chose an unusable way or an undeclared proxy;
 * OUT_OF_MEMORY. `*way` is empty unless the answer is OK.
 */
spisor_status runtime_routes_choose(const runtime_plugin_scope *requester, const char *url, const char *route_key,
                                    runtime_route_way *way, spisor_refusal *refusal);

/**
 * Tells the route that chose `way` what became of its request, `kind` a runtime_route_outcome_kind, as a call on the
 * route plugin's scope; nothing when no route chose it or that route ended.
 */
void runtime_routes_hear(const runtime_route_way *way, uint32_t kind, uint64_t latency_milliseconds);

/** Frees a way's texts and drops its hold on the route, leaving it empty. */
void runtime_route_way_free(runtime_route_way *way);

/**
 * Ends the route `scope` registered, if any, once its release has waited for every call on it: no call into the route
 * starts after this, and it waits for every one already counted.
 */
void runtime_routes_end_owned_by(runtime_plugin_scope *scope);

/** The scope's `routes` (runtime/routes.h), listed as a further service when the plugin's access grants routes. */
void runtime_scope_routes_fill(runtime_plugin_scope *scope);

/** runtime's description of runtime_routes, which weivel-describe writes from include/runtime/routes.h. */
const weivel_standard_description *runtime_routes_description(void);

#endif
