#ifndef HOST_SESSION_VENDOR_H
#define HOST_SESSION_VENDOR_H

#include "cJSON.h"
#include "launch_session.h"
#include "loader_start.h"

/** @file What a launch tells of enabled providers its session does not have (session_list.h). */

/**
 * Tells in warnings, ahead of the others, which enabled plugins are not installed, for which prompts are refused, and
 * else, unless a model is mapped, which providers were enabled after a session began that has none, so that what the
 * user sends goes to the application's own service; nothing for a standard without a `providerCapability`. 0 when memory
 * runs out.
 */
int host_warn_of_vendor(const launch_session *session, const loader_start *loader, int is_mapped, cJSON *warnings);

#endif
