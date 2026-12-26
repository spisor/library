#ifndef RUNTIME_ENTRY_LEFTOVERS_H
#define RUNTIME_ENTRY_LEFTOVERS_H

#include <stddef.h>

#include "cJSON.h"

/** Why the user finds something of an earlier entry still there, and what to do about it. */
#define RUNTIME_LEFT_STUCK_REASON "it, or something put there after it, could not be deleted"
#define RUNTIME_LEFT_STUCK_FIX "close the programs that use it, then "
#define RUNTIME_LEFT_ASIDE_REASON "you had changed the file beside it, which was written anew, so yours is kept here"
#define RUNTIME_LEFT_ASIDE_FIX "put what you still want of it into that file or elsewhere, then delete this one"
#define RUNTIME_LEFT_REPLACED_FIX                                                                                    \
    "set yours in that file again if you want it to stand; it stays until a version sets another"
#define RUNTIME_LEFT_CHANGED_REASON "you changed it, or put something into it, since it was written"
#define RUNTIME_LEFT_CHANGED_FIX "move it to another folder or delete it, then "

/**
 * What only an earlier entry declared: the records to take back with their paths, and the paths that stay because the
 * user changed them. runtime_free_entry_leftovers releases it, a zeroed one too.
 */
typedef struct runtime_entry_leftovers {
    double *sequences;
    size_t count;
    cJSON *paths;
    cJSON *changed;
} runtime_entry_leftovers;

/**
 * Fills *found with what `host` recorded at or beneath `root`, the folder of its entry, and `changes`, the entry as it
 * is declared now, no longer holds. A file the user changed since, a folder that holds one or anything no record
 * names, and what lies behind a link are among the changed. A member of a JSON file and a profile line are the host's
 * own there and are taken out, whatever else the file holds by then. The caller holds runtime_hosts_lock and has
 * applied changes; 0 when memory ran out.
 *
 * @implNote Only the entry's own folder is looked at, since the host's plugins record changes under the same id and
 * nothing tells theirs from the entry's anywhere else.
 */
int runtime_find_entry_leftovers(const char *state, const char *host, const char *root, const cJSON *changes,
                                 runtime_entry_leftovers *found);

/**
 * Takes back the records *found lists, its `paths` then naming those that could not be, which stay recorded for the
 * next entry written. 0 when memory ran out, what was not taken back then staying recorded too.
 */
int runtime_take_back_entry_leftovers(const char *state, const char *host, const char *root, const cJSON *changes,
                                      runtime_entry_leftovers *found);

void runtime_free_entry_leftovers(runtime_entry_leftovers *found);

#endif
