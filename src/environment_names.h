#ifndef SPISOR_ENVIRONMENT_NAMES_H
#define SPISOR_ENVIRONMENT_NAMES_H

#include "cJSON.h"

/** Whether left and right are equal when ASCII letters are compared ignoring case. */
int spisor_equal_ignoring_ascii_case(const char *left, const char *right);

/**
 * Whether two variable names, NUL-terminated UTF-8, name one variable on the OS named by windows: on Windows compared
 * ordinally ignoring case, as the OS compares them, so Path and PATH are one variable; elsewhere byte for byte. Every
 * place C checks, builds or reads an environment matches names through this.
 */
int spisor_environment_names_match(int windows, const char *left, const char *right);

/**
 * The string environment holds under name as the OS named by windows matches variable names, or NULL.
 *
 * @implNote The first entry that matches answers, as Object.keys(environment).find does.
 */
const char *spisor_environment_variable(const cJSON *environment, const char *name, int windows);

/** Takes name out of environment, in every spelling that is the same variable on the OS named by windows. */
void spisor_drop_environment_variable(cJSON *environment, const char *name, int windows);

#endif
