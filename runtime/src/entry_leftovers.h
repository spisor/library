#ifndef RUNTIME_ENTRY_LEFTOVERS_H
#define RUNTIME_ENTRY_LEFTOVERS_H

#include "cJSON.h"

/**
 * Takes back what `loader` recorded at or beneath `root`, the folder of its entry, and `changes`, the entry as it is
 * declared now, no longer holds: the files and folders only a version before declared. A file the user changed since, a
 * folder that holds one or anything of the user's, and what lies behind a link are left. They, or else what cannot be taken back, stay recorded for the next entry written, and
 * answer's message and fix say so. The caller holds runtime_hosts_lock and has
 * applied changes; 0 when memory ran out, what was not taken back then staying recorded too.
 *
 * @implNote Only the entry's own folder is looked at, since the loader's plugins record changes under the same id and
 * nothing tells theirs from the entry's anywhere else.
 */
int runtime_take_back_entry_leftovers(const char *state, const char *loader, const char *root, const cJSON *changes,
                                      cJSON *answer);

#endif
