#ifndef RUNTIME_BOOT_RESTORE_H
#define RUNTIME_BOOT_RESTORE_H

/**
 * Moves the spisor-boot an install set aside back where none stands, so that one stopped before it put the new one
 * there leaves no command without a program. What runs next calls this: a command, a start, a running layer's turn. 0
 * only when memory runs out.
 *
 * @implNote Only Windows sets a running program aside, and it has no step that replaces one, so between two moves
 * nothing stands there. The registry lock, which an install holds over both, is taken only when there is something to
 * move back.
 */
int runtime_restore_starter(const char *cache, const char *state);

/**
 * runtime_restore_starter for a caller that holds the registry lock, then deletes what is set aside and runs no more,
 * unless nothing stands there still. 0 only when memory runs out.
 */
int runtime_settle_starter(const char *cache);

#endif
