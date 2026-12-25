#ifndef CLI_REFUSAL_H
#define CLI_REFUSAL_H

#include <stddef.h>

#include "cJSON.h"

/** The {message, fix} refusal whose message is parts written one after another; NULL when memory runs out. */
cJSON *cli_refusal(const char *const *parts, size_t count, const char *fix);

/** The refusal of a program that did not start, reason being the system's; NULL when memory runs out. */
cJSON *cli_start_refusal(const char *executable, const char *reason);

#endif
