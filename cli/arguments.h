#ifndef CLI_ARGUMENTS_H
#define CLI_ARGUMENTS_H

#include <wchar.h>

/**
 * The UTF-8 copies of a wide argv, NULL-terminated and freed with cli_free_arguments; NULL when one is not
 * valid UTF-16 or memory runs out.
 */
char **cli_utf8_arguments(int count, wchar_t **wide);

void cli_free_arguments(char **arguments, int count);

#endif
