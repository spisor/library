#ifndef HOST_TOLD_NOTE_H
#define HOST_TOLD_NOTE_H

#include "cJSON.h"

/**
 * @file
 * What a launch told the user before the application drew over it, as `told: [line]` in the note it leaves in the
 * application's environment (launch_note.h): the first few thousand bytes of it, since a system refuses to start a
 * program with a variable too long.
 */

/** Adds the lines to the note `environment` carries; 0 when memory runs out. */
int host_add_told_lines(cJSON *environment, const cJSON *told);

/**
 * What the launch of loader_id told, from the note `environment` carries, one line after another, freed; NULL for
 * nothing.
 */
char *host_told_at_launch(const cJSON *environment, const char *loader_id);

#endif
