#ifndef RUNTIME_HOLDERS_LOCK_H
#define RUNTIME_HOLDERS_LOCK_H

#include "spisor/status.h"

typedef struct runtime_holders_guard runtime_holders_guard;

/**
 * Takes the lock file at path at now, in milliseconds since the epoch, so one process or thread at a time reads and
 * writes one background host's holders, waiting while another holds it; its folder must exist. SPISOR_OUT_OF_MEMORY
 * when memory runs out, SPISOR_REFUSED when it cannot be created, when a directory stands at path, or after thirty
 * seconds without it, *guard NULL for both; thirty seconds is three times as long as any live lock can hold out
 * before it counts as stale, so a lock that can never be read or taken refuses rather than waits for ever. Release
 * with runtime_unlock_holders.
 *
 * @implNote The lock is a file that stands whole at once, by a hard link that never replaces one, holding the locker's
 * pid, a space and a token of its own. A lock whose pid is not alive, or that is older than ten seconds, is stale and
 * taken: it is moved aside, and put back the same way when what was moved is not the lock judged. Only a file system
 * without links can show an empty lock, which is judged by its age alone, as its creator may still write its token.
 * The age is judged at now plus how long this call has waited, so a lock that ages while it waits is still taken; the
 * wait itself is a timeout on the clock.
 */
spisor_status runtime_lock_holders(const char *path, double now, runtime_holders_guard **guard);

/** Removes the lock, but only while it still holds this guard's token, and frees the guard. */
void runtime_unlock_holders(runtime_holders_guard *guard);

#endif
