#ifndef PROGRAM_ANSWER_H
#define PROGRAM_ANSWER_H

#include "cJSON.h"

/**
 * Writes answer to the file result an install named for it, in the results folder of its state place; 0 with *refusal
 * set, or with it NULL when memory runs out.
 */
int program_write_answer(const char *result, const cJSON *answer, cJSON **refusal);

/** program_write_answer of {refused: refusal}, NULL standing for memory that ran out; what cannot be written is let go. */
void program_write_refused(const char *result, const cJSON *refusal);

#endif
