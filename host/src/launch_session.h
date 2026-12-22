#ifndef HOST_LAUNCH_SESSION_H
#define HOST_LAUNCH_SESSION_H

#include "cJSON.h"
#include "host_context.h"

/**
 * @file
 * The layers one launch holds, as one session with those other launches of the loader hold. Whoever forms or repairs a
 * session holds the loader's launch lock while it does: it first joins every layer that runs, so none leaves for want
 * of a holder, then keeps each that still belongs to the session, and starts the others, the front door first and each
 * once the one before has planned its run. A layer that lost one it imports from belongs to it no more, since a host
 * program connects once, so it is started again too, and with it the windows it serves work again.
 */

/**
 * One launch's part in the session of loader_id: the context it reads, `starts`, {host id: start} of the background
 * hosts and then each layer, `layers` in the order hosts' layer_start answered them, `holder`, this process, and once
 * it runs `application`, 0 before; `pids`, the process of each layer it holds; `published`, the environment the front
 * door published; whether its layers cross into each other; and how its watch of them stands.
 */
typedef struct launch_session {
    const host_context *context;
    const char *loader_id;
    const cJSON *starts;
    const cJSON *layers;
    double holder;
    double application;
    cJSON *pids;
    cJSON *published;
    int crosses;
    int broken_looks;
    int gave_up;
} launch_session;

/** How often host_watch_session looks at a session whose layers cross into each other. */
#define HOST_SESSION_WATCH_MILLISECONDS 1000u

/**
 * Forms or joins the session and waits until each layer is ready, writing what a layer warns its user of to stderr; 0
 * with *refusal set when a hold is refused, a layer publishes a refusal or ends before it is ready, or the launch's one
 * deadline passes, nothing then held, or with it NULL when memory runs out. Closed with host_close_session once opened.
 */
int host_open_session(launch_session *session, cJSON **refusal);

/**
 * Holds every host for the application's process as well, so a launcher killed hard leaves each one serving it until it
 * exits; what cannot be held is written to stderr and never ends the launch.
 */
void host_hold_for_application(launch_session *session, double application);

/**
 * Looks at a session whose layers cross into each other, and repairs it when one ended, so an open window goes on. One
 * it cannot repair is written to stderr with why, and left until another launch repairs it.
 */
void host_watch_session(launch_session *session);

/** Releases every hold of the launch and its application, and frees what the session holds. */
void host_close_session(launch_session *session);

#endif
