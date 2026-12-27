#ifndef RUNTIME_INSTALL_FINISH_H
#define RUNTIME_INSTALL_FINISH_H

#include "cJSON.h"
#include "install_run.h"

/**
 * @file
 * What an install does once its set is in use, from what the set itself keeps as `unfinished`, without the network, so
 * that whatever starts next finishes an install that was stopped there:
 *
 *     {sources: [<source>], enable: [<plugin id>], applications: [<the report's row>], approvedCommands?: [<name>],
 *      loaders: [{id, application}], background: [{id, start?}], javascript?: <the runtime found>}
 *
 * Every step is one a repeat finds done. The commands and entries of the set before keep working until theirs is
 * replaced.
 */

/**
 * Does what unfinished names for run->draft, the set in use, reporting what was refused; *left is what a later start
 * has to try again, NULL for nothing. 0 when memory runs out.
 */
int runtime_finish_steps(runtime_install_run *run, const cJSON *unfinished, cJSON **left);

/**
 * Has the set in use keep left, NULL for nothing, in the place of unfinished, unless another set or another finish took
 * its place; 0 with *refusal set, or with it NULL when memory runs out.
 */
int runtime_settle_unfinished(const runtime_install_run *run, const cJSON *unfinished, const cJSON *left,
                              cJSON **refusal);

/**
 * Puts a missing starter back and finishes the install the set in use keeps unfinished, asked by everything that
 * starts: 1 when nothing is left; 0 with *refusal the first thing refused, which the next start tries again, or with
 * it NULL when memory runs out.
 */
int runtime_finish_install(const cJSON *places, const cJSON *environment, cJSON **refusal);

#endif
