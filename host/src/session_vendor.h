#ifndef HOST_SESSION_VENDOR_H
#define HOST_SESSION_VENDOR_H

#include "cJSON.h"
#include "launch_session.h"
#include "loader_start.h"

/** @file What a launch tells of enabled providers its session does not have (session_list.h). */

/**
 * Tells in warnings, ahead of the others, for which plugins prompts are refused, those that `settings`, the loader's as they
 * stand now, enable and that are not installed, and the providers that were installed only after the session began; and
 * else, unless a model is mapped, which providers were enabled after a session began that has none, so that what the
 * user sends goes to the application's own service; nothing for a standard without a `providerCapability`. 0 when memory
 * runs out.
 */
int host_warn_of_vendor(const launch_session *session, const loader_start *loader, const cJSON *settings, int is_mapped,
                        cJSON *warnings);

/**
 * Tells in warnings, ahead of the others, that the application of standard, which has no login of its own, has none of the
 * slots in `own_login` answered by it; nothing for no slot. 0 when memory runs out.
 */
int host_warn_of_missing_login(const cJSON *standard, const cJSON *own_login, cJSON *warnings);

#endif
