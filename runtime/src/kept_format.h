#ifndef RUNTIME_KEPT_FORMAT_H
#define RUNTIME_KEPT_FORMAT_H

#include "cJSON.h"

/**
 * Whether this version reads a file runtime keeps: one that states no `format`, which is format 1, or states 1.
 *
 * Any other was written by a newer version. A reader refuses it, leaves it byte for byte and never takes it for absent:
 * what it holds, a key, a running process or the bundles in use, would else be lost to the older version. A record of a
 * running process ends with that process, whoever wrote it: record_head.h.
 */
int runtime_is_known_format(const cJSON *file);

/** The format this version writes and reads. */
#define RUNTIME_KEPT_FORMAT 1

/** What a user does about a file a newer version wrote. */
#define RUNTIME_NEWER_FORMAT_FIX "update, then try again; the file was left unchanged"

#endif
