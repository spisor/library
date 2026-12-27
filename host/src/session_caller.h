#ifndef HOST_SESSION_CALLER_H
#define HOST_SESSION_CALLER_H

#include <stddef.h>

#include "cJSON.h"
#include "launch_place.h"

/** @file Whom a session is opened for: it writes nothing itself and keeps no flag of its own, but asks and tells its caller. */

/** What a wait is for: that the session opens and is held, or that a layer nobody holds ends its plugins. */
typedef enum host_wait { HOST_WAIT_OPENING, HOST_WAIT_LEAVING } host_wait;

/**
 * say gets each entry the user is to read, a line and what they can do about it, NULL for nothing, neither with a line
 * end or anything a terminal acts on; asks_to_stop is whether such a wait is to be given up now, asked by each at least
 * every 100 ms, and only reads. Both are called on the thread that opens or closes the session and on that of its watch.
 */
typedef struct host_caller {
    void *context;
    void (*say)(void *context, const char *line, const char *fix);
    int (*asks_to_stop)(void *context, host_wait wait);
} host_caller;

/** Says parts as one line with fix, NULL for none, as one entry; nothing to a caller that is NULL. */
void host_say(const host_caller *caller, const char *const *parts, size_t count, const char *fix);

/** Says parts and the refusal's message as one line, with its fix as the user of place can run it. */
void host_say_refusal(const host_launch_place *place, const host_caller *caller, const char *const *parts, size_t count,
                      const cJSON *refusal);

/** Whether the caller asks for such a wait to end; never one that is NULL. */
int host_asks_to_stop(const host_caller *caller, host_wait wait);

#endif
