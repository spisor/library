#ifndef RUNTIME_ABANDONED_WRITES_H
#define RUNTIME_ABANDONED_WRITES_H

#include "cJSON.h"

/**
 * Deletes what a process that ended while it replaced the file at path left beside it, the new content under a name of
 * its own that never took the file's. One of a process that still runs stays. 0 when memory runs out.
 */
int runtime_remove_abandoned_writes(const char *path);

/** runtime_remove_abandoned_writes for the file each of changes, or of a host's records of them, is about. */
int runtime_remove_abandoned_writes_of(const cJSON *changes);

#endif
