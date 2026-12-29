#ifndef PROGRAM_COMMAND_ANSWER_H
#define PROGRAM_COMMAND_ANSWER_H

#include "cJSON.h"
#include "cli/quiet_run.h"

/**
 * @file
 * What a command of an application said, read for a page. `command` is the command as a user types it. A refusal is a
 * {message, fix}, NULL when memory ran out.
 */

/**
 * The JSON of `answer`'s standard output, freed by the caller; NULL with *refusal set to why there is none: what the
 * command said on standard error, that it said more than is kept, or that it is no JSON. A byte order mark before it is
 * passed over. JSON is answered whatever the command ended with, so who needs it to have succeeded looks at
 * `answer`'s exit_code.
 */
cJSON *spisor_program_said_json(const cli_quiet_answer *answer, const char *command, cJSON **refusal);

/** Why the command failed: the last line it wrote on standard error, else its exit code. */
cJSON *spisor_program_said_failure(const cli_quiet_answer *answer, const char *command);

#endif
