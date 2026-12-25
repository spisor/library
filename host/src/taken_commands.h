#ifndef HOST_TAKEN_COMMANDS_H
#define HOST_TAKEN_COMMANDS_H

#include "cli/output.h"
#include "application_choices.h"
#include "cJSON.h"
#include "host_context.h"

/**
 * Asks for each command name `loaders`, an install report's rows, left out because a program on the PATH holds it,
 * whether the user has it taken over, naming the program and every file that is moved for it; the names answered with yes, freed, none once ask can ask
 * nothing. NULL when memory runs out.
 */
cJSON *host_approve_taken_commands(const host_context *context, const cJSON *loaders, host_question ask, void *asked);

/**
 * Says on standard error of each name left out of loaders, an install report's rows, what starts it and how it is taken.
 * The exit code: CLI_EXIT_REFUSED when one of asked, the names the user wanted taken, is among them, else CLI_EXIT_DONE.
 */
int host_report_names_left_out(const cJSON *loaders, const cJSON *asked);

#endif
