#ifndef PROGRAM_TAKE_BACK_H
#define PROGRAM_TAKE_BACK_H

#include "cJSON.h"
#include "program/state.h"

/** Whether version is the one the program is registered at, any version for NULL; -1 when memory runs out. */
int program_is_registered(const spisor_program *program, const char *version);

/**
 * Has refusal, for which an install did not come to its end, say what stays of the registration it made. One that was
 * the program's first, was_registered being 0, is taken back, with its commands and what of the entry the disk still
 * holds, unless the program also runs elsewhere. Nothing when this version was not registered.
 *
 * @implNote Not hosts' remove, which also takes the program out of the set in use: it stays installed, and its row of
 * the unfinished install has the next start try again.
 */
void program_settle_refused(spisor_program *program, int was_registered, cJSON *refusal);

#endif
