#ifndef RUNTIME_ABANDONED_WRITES_H
#define RUNTIME_ABANDONED_WRITES_H

/**
 * Deletes what a process that ended while it replaced the file at path left beside it, or beside the file a link there
 * leads to: the new content under a name of its own that never took the file's. One of a process that still runs stays.
 * 0 when memory runs out.
 */
int runtime_remove_abandoned_writes(const char *path);

#endif
