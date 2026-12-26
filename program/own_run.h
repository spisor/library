#ifndef PROGRAM_OWN_RUN_H
#define PROGRAM_OWN_RUN_H

#include "cJSON.h"
#include "program/state.h"

/**
 * Records that this process runs the program and has a thread stamp the record until program_finish_run; 0 with *refusal
 * set, or with it NULL when memory runs out.
 *
 * @implNote Written before anything of the set in use is read: from then on no sweep takes this version and no install
 * replaces it, so what is read next cannot be taken away in between.
 */
int program_start_run(spisor_program *program, cJSON **refusal);

/** Adds the versions of libraries, {<id>: {version}}, to the record; 0 as program_start_run. */
int program_add_to_run(spisor_program *program, const cJSON *libraries, cJSON **refusal);

/** Ends the thread and removes the record; nothing when none was started. */
void program_finish_run(spisor_program *program);

#endif
