#ifndef HOST_SESSION_AWAITED_H
#define HOST_SESSION_AWAITED_H

#include "cJSON.h"
#include "loader_start.h"
#include "session_look.h"
#include "session_variables.h"

/** @file What a launch makes of the providers that are not in its session yet but may still join it. */

/** The providers of a session: the names of those that may still join it, freed, NULL for none, and whether one is there. */
typedef struct session_providers {
    char *awaited;
    int has_ready;
} session_providers;

/**
 * Sets providers->awaited to those of loader's plugins that provide what its standard's `providerCapability` names while
 * wire, the session's record, NULL for none, has their layer started again, joined by commas and freed; NULL when each
 * is there or stays away until the session ends. providers->has_ready is whether one is in a layer the session has. 0 when memory runs out.
 */
int host_awaited_providers(const launch_session *session, const loader_start *loader, const cJSON *wire,
                           session_providers *providers);

/**
 * Has the session's limits count what the awaited providers offered at earlier starts, else says that a size is assumed
 * for it, in *models; nothing for a session awaiting none or whose limits are the user's map's. 0 when memory runs out.
 */
int host_count_awaited_models(const runtime_model_sizes *sizes, session_models *models);

/**
 * Tells in warnings, ahead of the others, how a session that awaits providers decides its tiers and with which window,
 * the one environment holds; 0 when memory runs out.
 */
int host_warn_of_awaited(const cJSON *environment, const cJSON *standard, const session_facts *facts, cJSON *warnings);

#endif
