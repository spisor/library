#ifndef SPISOR_GROUP_END_H
#define SPISOR_GROUP_END_H

#include <sys/types.h>

/**
 * Kills every process of `group` and waits until each has ended, one that nobody has reaped yet counting as ended; for
 * five seconds at most, since the system may hold one in a call no signal ends. The caller has a member of the group it
 * has not reaped, so the id names no other group meanwhile.
 *
 * @implNote A kill returns before what it killed has ended, and whether a group still stands cannot be asked with a
 * signal, which a process nobody has reaped takes too. The kill is repeated with each look, for a process that a member
 * was forking as the last one landed.
 */
void spisor_group_end(pid_t group);

#endif
