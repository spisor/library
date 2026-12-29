#ifndef CLI_WINDOWS_LINE_H
#define CLI_WINDOWS_LINE_H

#include <wchar.h>

#include "cJSON.h"

/**
 * The command line that starts executable with arguments, an array of strings, freed: a .cmd or .bat file through the
 * command shell environment names, this process's own when NULL, which then is the program to start. NULL with *refusal
 * set when arguments would not reach executable whole, or with it NULL when memory runs out.
 */
wchar_t *cli_windows_line(const char *executable, const cJSON *arguments, const cJSON *environment, cJSON **refusal);

/** Whether Windows takes each of arguments, which it does of UTF-8 alone. */
int cli_are_encoded(const cJSON *arguments);

/** That executable was not started since an argument is no UTF-8, which is not repeated; NULL when memory runs out. */
cJSON *cli_unencoded_refusal(const char *executable);

#endif
