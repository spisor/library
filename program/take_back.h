#ifndef PROGRAM_TAKE_BACK_H
#define PROGRAM_TAKE_BACK_H

#include "cJSON.h"
#include "program/state.h"

/** Whether version is the one the program is registered at, any version for NULL; -1 when memory runs out. */
int program_is_registered(const spisor_program *program, const char *version);

/**
 * Has refusal, for which an install did not come to its end, say what stays of the registration it made. One that was
 * the program's first, was_registered being 0, is taken back, with its commands and what of the entry the disk still
 * holds, unless the program also runs elsewhere. Nothing when this version was not registered. One nobody can read
 * stays, and is said to.
 *
 * @implNote Not hosts' remove, which also takes the program out of the set in use: it stays installed, and its row of
 * the unfinished install has the next start try again.
 *
 * @implNote Looking for another run and taking back are no one step: a lock held over both would be the registry's,
 * which reversing and forgetting take themselves. So a program started in between loses its registration at worst: it
 * goes on with the libraries it loaded, its commands are gone, and its next start registers it again.
 */
void program_settle_refused(spisor_program *program, int was_registered, cJSON *refusal);

#endif
