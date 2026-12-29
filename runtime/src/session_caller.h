#ifndef RUNTIME_SESSION_CALLER_H
#define RUNTIME_SESSION_CALLER_H

#include <stddef.h>

#include "cJSON.h"
#include "launch_place.h"

/**
 * @file Whom a session is opened for: it writes nothing itself and keeps no flag of its own, but asks and tells its
 * caller.
 */

/** What a wait is for: that the session opens and is held, or that a layer nobody holds ends its plugins. */
typedef enum runtime_wait { RUNTIME_WAIT_OPENING, RUNTIME_WAIT_LEAVING } runtime_wait;

/**
 * say gets each entry the user is to read, a line and what they can do about it, NULL for nothing, neither with a line
 * end or anything a terminal acts on, and whether it is over once it was read, as that a wait goes on; asks_to_stop is
 * whether such a wait is to be given up now, asked by each at least every 100 ms, but while runtime_end_looked_at waits
 * for a killed layer to be gone, and only reads. Both are called on the thread that opens or closes the session and on
 * that of its watch.
 */
typedef struct runtime_caller {
    void *context;
    void (*say)(void *context, const char *line, const char *fix, int is_passing);
    int (*asks_to_stop)(void *context, runtime_wait wait);
} runtime_caller;

/** Says parts as one line with fix, NULL for none, as one entry; nothing to a caller that is NULL. */
void runtime_say(const runtime_caller *caller, const char *const *parts, size_t count, const char *fix);

/** Says parts and the refusal's message as one line, with its fix as the user of place can run it. */
void runtime_say_refusal(const runtime_launch_place *place, const runtime_caller *caller, const char *const *parts,
                         size_t count,
                      const cJSON *refusal);

/** Whether the caller asks for such a wait to end; never one that is NULL. */
int runtime_asks_to_stop(const runtime_caller *caller, runtime_wait wait);

#endif
