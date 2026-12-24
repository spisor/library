#ifndef RUNTIME_KEPT_FILE_H
#define RUNTIME_KEPT_FILE_H

#include "cJSON.h"
#include "kept_format.h"

/**
 * Whether a file of a newer version stands at path, which nothing may then write over or delete, whoever runs. 0 with
 * *refusal NULL for none; 1 with *refusal saying so, naming the file as what; 1 with *refusal NULL when memory runs out.
 */
int runtime_is_newer_file(const char *path, const char *what, cJSON **refusal);

/** As runtime_is_newer_file for the record of a process, which counts only while that process runs (record_head.h). */
int runtime_is_newer_record_file(const char *path, const char *what, cJSON **refusal);

/** The refusal of the file at path, named as what, that a newer version wrote; NULL when memory runs out. */
cJSON *runtime_newer_file_refusal(const char *what, const char *path);

#endif
