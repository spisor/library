#ifndef CLI_NPM_SHIM_H
#define CLI_NPM_SHIM_H

#include "cJSON.h"

/**
 * What the batch file npm writes for a package's command starts: `target`, the file in the package, relative to the
 * batch file's folder, handed after `options` to `interpreter`, the bare name of the program that runs it, or started
 * itself when interpreter is NULL.
 */
typedef struct cli_npm_shim {
    char *interpreter;
    cJSON *options;
    char *target;
} cli_npm_shim;

/**
 * Reads text, a batch file, as the shim npm's cmd-shim writes, word for word; 1 with shim filled, for
 * cli_free_npm_shim, or 0 for any other batch file, or with *out_of_memory set.
 *
 * @implNote Word for word, because a shim that does anything more, such as setting a variable for its program, does it
 * only when it runs.
 */
int cli_read_npm_shim(const char *text, cli_npm_shim *shim, int *out_of_memory);

void cli_free_npm_shim(cli_npm_shim *shim);

/**
 * The start the npm shim at batch makes of arguments on Windows, as {executable, arguments}: the program it names, the
 * interpreter beside the shim or else on the PATH of environment (this process's own when NULL). NULL when batch is no
 * npm shim or what it starts is itself no .exe or .com, or with *out_of_memory set.
 */
cJSON *cli_npm_shim_start(const char *batch, const cJSON *arguments, const cJSON *environment, int *out_of_memory);

#endif
