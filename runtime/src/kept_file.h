#ifndef RUNTIME_KEPT_FILE_H
#define RUNTIME_KEPT_FILE_H

#include "cJSON.h"
#include "kept_format.h"

/**
 * Whether a file of a newer version stands at path, which nothing may then write over or delete; one that is the record of
 * a process which is gone (record_head.h) does not count. 0 with *refusal NULL
 * for none; 1 with *refusal saying so, naming the file as what; 1 with *refusal NULL when memory runs out.
 */
int runtime_is_newer_file(const char *path, const char *what, cJSON **refusal);

/** The refusal of the file at path, named as what, that a newer version wrote; NULL when memory runs out. */
cJSON *runtime_newer_file_refusal(const char *what, const char *path);

#endif
