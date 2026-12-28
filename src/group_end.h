#ifndef SPISOR_GROUP_END_H
#define SPISOR_GROUP_END_H

#include <sys/types.h>

/** How long a run waits in all for what it told to end. */
#define SPISOR_ENDING_MILLISECONDS 5000

/**
 * Kills every process of `group`, reaps `holder`, a child of this process in the group that is not reaped yet, so that
 * the id names no other group before, and waits until every process of the group has ended, one that nobody has reaped
 * yet counting as ended: 1 then, and 0 when that is not known by `until` on the monotonic clock.
 *
 * @implNote A kill returns before what it killed has ended. Whether anyone is left is asked with a signal that does
 * nothing first, which costs nothing for the group that is empty as most are; only then is it looked at who that is,
 * since one nobody has reaped takes the signal too. Linux kills a group whole, a process being forked in it included.
 * On macOS a kill can miss that one, so there it is repeated with each look and the holder reaped last.
 */
int spisor_group_end(pid_t group, pid_t holder, double until);

#endif
