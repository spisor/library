#ifndef SPISOR_LATE_REAP_H
#define SPISOR_LATE_REAP_H

#include <sys/types.h>

/**
 * Reaps pid, a child of this process that was told to end or is waited for no longer, waiting until `until` on the
 * monotonic clock: 1 once it is reaped or cannot be waited for, 0 for one the system still holds then, which is reaped as
 * soon as it ends. Either way the id is the caller's no more.
 *
 * @implNote A thread of its own waits for the late one, so its id names no other process before it is reaped and no
 * caller has to come back for it. The library stays loaded from then on, since the thread runs its code. Where no thread
 * can be started the child stays unreaped until this process ends.
 */
int spisor_reap_by(pid_t pid, double until);

#endif
