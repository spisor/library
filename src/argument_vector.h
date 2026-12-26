#ifndef SPISOR_ARGUMENT_VECTOR_H
#define SPISOR_ARGUMENT_VECTOR_H

#include "cJSON.h"

/**
 * executable and each of arguments, an array of strings or NULL, ended by NULL, as execv takes them. The vector alone is
 * freed, its texts being the caller's; NULL when memory runs out.
 */
char **spisor_argument_vector(const char *executable, const cJSON *arguments);

/**
 * The string members of environment, an object, as NAME=VALUE ended by NULL, as execve takes them; freed with
 * spisor_free_environment_vector. NULL when memory runs out.
 */
char **spisor_environment_vector(const cJSON *environment);

void spisor_free_environment_vector(char **vector);

#endif
