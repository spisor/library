#ifndef PROGRAM_SECRET_ANSWERS_H
#define PROGRAM_SECRET_ANSWERS_H

#include <stddef.h>

#include "cJSON.h"

/**
 * The secrets of inputs, an action's declared inputs, given in text, the length bytes of a standard input: a line each
 * in the order declared, the last one everything left, so one of several lines stands last, each without the line end
 * after it. {name: value}, an empty one that is optional left out; NULL with *refusal set when one that is not is empty
 * or text is no UTF-8, or with it NULL when memory runs out.
 */
cJSON *program_secrets_in(const cJSON *inputs, const char *text, size_t length, cJSON **refusal);

/**
 * The secrets of inputs the user gives, as program_secrets_in answers them: each asked for on the controlling terminal
 * without showing it when standard input is a terminal, else read from standard input to its end, which stderr says.
 * Refused also when the terminal cannot hide what is typed, and whenever cli_ask_secret gives no answer.
 */
cJSON *program_read_secrets(const cJSON *inputs, cJSON **refusal);

#endif
