#ifndef CLI_OPTIONS_H
#define CLI_OPTIONS_H

#include <stddef.h>

#include "cJSON.h"

/** What stands after this argument is no option, whatever it looks like. */
#define CLI_END_OF_OPTIONS "--"

/** One --name option taking a value, given as --name value or --name=value, as often as it is given. */
typedef struct cli_option {
    const char *name;
    cJSON *values;
} cli_option;

/**
 * Reads arguments into each option's values, an array of strings in the order given, and every other
 * argument into positionals, which may be NULL when the command takes none. Every argument after
 * CLI_END_OF_OPTIONS, which itself is dropped, is a positional. 1, or 0 with *problem set to
 * a message the caller frees, for an option it does not know, one missing its value, or a positional it
 * takes none of. cli_free_options frees the values.
 *
 * @implNote A positional too many is never repeated in the message, since it may be a secret.
 */
int cli_parse_options(int count, char **arguments, cli_option *options, size_t option_count, cJSON *positionals,
                       char **problem);

void cli_free_options(cli_option *options, size_t option_count);

/** The last value of option, or NULL when it was not given. */
const char *cli_last_value(const cli_option *option);

#endif
