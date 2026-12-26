#ifndef RUNTIME_KEPT_BESIDE_H
#define RUNTIME_KEPT_BESIDE_H

#include "cJSON.h"

/** At most so many contents of the user's are kept beside one file. */
#define RUNTIME_MOST_KEPT_BESIDE 99

/**
 * The path of the number-th file, counted from 1, that keeps what the user made of the file at path: `<path>.yours`,
 * then `<path>.yours-2`; whether it fits.
 */
int runtime_kept_beside_path(const char *path, int number, char *kept, size_t size);

/** Adds the path of every file that is kept so beside the one at path to paths, an array; 0 when memory runs out. */
int runtime_name_kept_beside(const char *path, cJSON *paths);

#endif
